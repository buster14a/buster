// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Standalone thin linker executable hosting the foreign linker directly.
// Avoids mapping and advising the full compiler executable for link-foreign invocations.

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <stdint.h>
#include <inttypes.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <limits.h>
#include <errno.h>
#include <time.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>

#include <buster/base.h>
#include <buster/isa.h>
#include <cpuid.h>
// cpu's functions stay inside the program, as `static` ones do (docs/modules.md, "Programs that are still one file").
#pragma clang attribute push(__attribute__((internal_linkage)), apply_to = function)
#include <buster/cpu.c>
#pragma clang attribute pop
#include <buster/string.h>

#define BUSTER_COMPILE_TIME_STRING_LENGTH(literal) (sizeof(literal) - 1)
#define BUSTER_S8_INIT(literal) { literal, BUSTER_COMPILE_TIME_STRING_LENGTH(literal) }
#define BUSTER_S8(literal) ((String8)BUSTER_S8_INIT(literal))
#define BUSTER_LINKER_ENTRY static

// buster-ld links standalone rather than with main.c's units; do not emit extern ASan references to main.c's tables.
#ifdef BUSTER_EXECUTABLE_UNIT
#undef BUSTER_EXECUTABLE_UNIT
#endif


#include <buster/base_unity.c>
#include <buster/linker/link.c>
#include <buster/linker/import.c>
#include <buster/linker/runtime.c>
#include <buster/linker/write.c>
#include <buster/linker/inflate.c>
#include <buster/linker/zstd.c>
#define BUSTER_LD_DAEMON 1
// The resolution's shared arena, 64 GiB as the link's own (linker/driver.c) rather than link-foreign's 1 TiB: the
// daemon keeps each cached link's arenas, and their reservations, not their pages, bound how many it keeps (#5397: on
// the 9700X 1 TiB a link left room for about 85 entries in the address space the daemon allows itself).
#define BUSTER_FOREIGN_ARENA_BYTES (1ull << 36)
#include <buster/linker/resolve.c>
#include <buster/linker/unwind.c>
#include <buster/linker/gc.c>
#include <buster/linker/convert.c>
#include <buster/linker/gc_link.c>
#include <buster/linker/literals.c>
#include <buster/linker/relink.c>
#include <buster/linker/driver.c>
#include <buster/linker/response.c>
#include <buster/linker/daemon_merged.c>
#include <buster/linker/daemon.c>

#if defined(BUSTER_HOST_STATIC) && BUSTER_HOST_STATIC
void __wrap___register_frame_info(const void* begin, void* object);
void* __wrap___deregister_frame_info(const void* begin);

void __wrap___register_frame_info(const void* begin, void* object)
{
    BUSTER_UNUSED(begin);
    BUSTER_UNUSED(object);
}

void* __wrap___deregister_frame_info(const void* begin)
{
    BUSTER_UNUSED(begin);
    return NULL;
}
#endif

static bool buster_ld_parse_uint32(const char* text, uint32_t* out)
{
    uint64_t val = 0;
    bool ok = text != 0 && text[0] != 0;
    for (const char* p = text; ok && *p != 0; p += 1)
    {
        ok = *p >= '0' && *p <= '9';
        val = val * 10 + (uint64_t)(*p - '0');
        ok = ok && val <= UINT32_MAX;
    }
    if (ok)
    {
        *out = (uint32_t)val;
    }
    return ok;
}

static int buster_ld_main(int argc, char** argv)
{
    int result = 1;
    arena_limits_fix();
    arena_page_policy(getenv("BUSTER_HUGE_PAGES"), true);

    bool is_daemon = false;
    bool is_stop = false;
    bool is_ping = false;
    const char* socket_path = getenv("BUSTER_LD_SOCKET");
    uint32_t daemon_lanes = 0;
    uint32_t daemon_entries = 0;
    bool mode_valid = true;

    for (int i = 1; mode_valid && i < argc; i += 1)
    {
        // The words below have two dashes, which a compiler driver's few others share.
        if (argv[i][0] != '-' || argv[i][1] != '-')
        {
            continue;
        }
        if (strcmp(argv[i], "--daemon") == 0)
        {
            is_daemon = true;
        }
        else if (strcmp(argv[i], "--stop") == 0)
        {
            is_stop = true;
        }
        else if (strcmp(argv[i], "--ping") == 0)
        {
            is_ping = true;
        }
        else if (strcmp(argv[i], "--socket") == 0)
        {
            mode_valid = i + 1 < argc && argv[i + 1][0] != 0;
            if (mode_valid)
            {
                socket_path = argv[++i];
            }
        }
        else if (foreign_starts_with(argv[i], "--socket="))
        {
            const char* val = argv[i] + 9;
            mode_valid = val[0] != 0;
            socket_path = val;
        }
        else if (strcmp(argv[i], "--lanes") == 0 && i + 1 < argc)
        {
            mode_valid = buster_ld_parse_uint32(argv[i + 1], &daemon_lanes);
            i += 1;
        }
        else if (foreign_starts_with(argv[i], "--lanes="))
        {
            mode_valid = buster_ld_parse_uint32(argv[i] + 8, &daemon_lanes);
        }
        else if (strcmp(argv[i], "--entries") == 0 && i + 1 < argc)
        {
            mode_valid = buster_ld_parse_uint32(argv[i + 1], &daemon_entries) && daemon_entries != 0 && daemon_entries <= BUSTER_LD_LINK_LRU_MAX;
            i += 1;
        }
        else if (foreign_starts_with(argv[i], "--entries="))
        {
            mode_valid = buster_ld_parse_uint32(argv[i] + 10, &daemon_entries) && daemon_entries != 0 && daemon_entries <= BUSTER_LD_LINK_LRU_MAX;
        }
    }

    // --entries sizes a daemon's cache of links (#5397): a link or a client request has none.
    mode_valid = mode_valid && (daemon_entries == 0 || is_daemon);
    if (!mode_valid)
    {
        fprintf(stderr, "buster-ld: invalid --socket, --lanes or --entries value (--entries takes 1 to %u, with --daemon)\n", BUSTER_LD_LINK_LRU_MAX);
    }
    else if (is_daemon)
    {
        result = buster_ld_daemon_run(socket_path, daemon_lanes, daemon_entries);
    }
    else if (is_stop || is_ping)
    {
        if (socket_path == 0 || socket_path[0] == 0)
        {
            fprintf(stderr, "buster-ld: %s requires --socket PATH or BUSTER_LD_SOCKET\n", is_stop ? "--stop" : "--ping");
        }
        else
        {
            int client_exit = 1;
            const DaemonRequestKind req_kind = is_stop ? DAEMON_REQ_STOP : DAEMON_REQ_PING;
            if (buster_ld_client_request(socket_path, req_kind, 0, 0, &client_exit))
            {
                result = client_exit;
            }
            else
            {
                fprintf(stderr, "buster-ld: cannot connect to daemon socket %s\n", socket_path);
            }
        }
    }
    else
    {
        int client_exit = 1;
        const bool forward = socket_path != 0 && socket_path[0] != 0;
        const int send_argc = argc > 1 ? argc - 1 : 0;
        char** const send_argv = argc > 1 ? argv + 1 : argv;
        if (forward && buster_ld_client_request(socket_path, DAEMON_REQ_LINK, send_argc, send_argv, &client_exit))
        {
            result = client_exit;
        }
        else if (main_response_expand(&argc, &argv))
        {
            if (forward)
            {
                char** const stripped = argc > 0 ? malloc((size_t)(argc + 1) * sizeof(char*)) : 0;
                if (stripped != 0)
                {
                    int scount = 1;
                    stripped[0] = argv[0];
                    const int start_i = argc > 1 && strcmp(argv[1], "link-foreign") == 0 ? 2 : 1;
                    for (int i = start_i; i < argc; i += 1)
                    {
                        if (strcmp(argv[i], "--socket") == 0 && i + 1 < argc)
                        {
                            i += 1;
                        }
                        else if (!foreign_starts_with(argv[i], "--socket="))
                        {
                            stripped[scount++] = argv[i];
                        }
                    }
                    stripped[scount] = 0;
                    result = run_foreign_link(scount - 1, stripped + 1);
                    free(stripped);
                    if (BUSTER_SANITIZER_RESOURCES)
                    {
                        main_response_release(&main_response_arguments);
                    }
                }
                else
                {
                    const bool has_subcommand = argc > 1 && strcmp(argv[1], "link-foreign") == 0;
                    const int count = has_subcommand ? argc - 2 : (argc > 1 ? argc - 1 : 0);
                    char** const arguments = has_subcommand ? argv + 2 : (argc > 1 ? argv + 1 : argv);
                    result = run_foreign_link(count, arguments);
                    if (BUSTER_SANITIZER_RESOURCES)
                    {
                        main_response_release(&main_response_arguments);
                    }
                }
            }
            else
            {
                const bool has_subcommand = argc > 1 && strcmp(argv[1], "link-foreign") == 0;
                const int count = has_subcommand ? argc - 2 : (argc > 1 ? argc - 1 : 0);
                char** const arguments = has_subcommand ? argv + 2 : (argc > 1 ? argv + 1 : argv);
                result = run_foreign_link(count, arguments);
                if (BUSTER_SANITIZER_RESOURCES)
                {
                    main_response_release(&main_response_arguments);
                }
            }
            lane_exit_helper_start();
        }
    }
    return result;
}

// Baseline x86-64 before glibc starts until the CPU is known to run this build's version of the linker (#5672,
// cpu.h): a CPU or OS without its AVX-512 gets a line on standard error and exit status 1, not SIGILL. Static
// executables enter at buster_ld_entry, because amd64v3 glibc's own startup would raise SIGILL on an older CPU
// before main could refuse; on the Zen 5 version it jumps to crt1's _start with the original frame, dropping a
// leading --host-tier=NAME. A link without that entry checks at main instead.
static bool buster_ld_tier_checked;

BUSTER_HOST_BASELINE __attribute__((used, noinline)) static uintptr_t* buster_ld_start_c(uintptr_t* entry_sp)
{
    bool forced = false;
    const HostTier tier = host_tier_start("buster-ld", (int)entry_sp[0], (char**)(entry_sp + 1), &forced);
    if (tier != HOST_TIER_ZEN5)
    {
        if (tier == HOST_TIER_V3)
        {
            host_tier_unbuilt("buster-ld");
        }
        host_tier_exit(1);
    }
    if (forced)
    {
        const uintptr_t program = entry_sp[1];
        entry_sp[1] = entry_sp[0] - 1u;
        entry_sp[2] = program;
        entry_sp += 1;
    }
    buster_ld_tier_checked = true;
    return entry_sp;
}

__attribute__((section(".text.buster_host_start"), naked, noreturn, used)) void buster_ld_entry(void);
void buster_ld_entry(void)
{
    __asm__("movq %rsp, %rdi\n"
            "call buster_ld_start_c\n"
            "movq %rax, %rsp\n"
            "xorl %ebp, %ebp\n"
            "xorl %edx, %edx\n"
            "jmp _start\n");
}

// The fallback for a link without -Wl,-e,buster_ld_entry: baseline until the CPU is known to run this build's
// version, with glibc's start-up already done.
BUSTER_HOST_BASELINE int main(int argc, char** argv)
{
    int result = 1;
    if (buster_ld_tier_checked)
    {
        result = buster_ld_main(argc, argv);
    }
    else
    {
        bool forced = false;
        const HostTier tier = host_tier_start("buster-ld", argc, argv, &forced);
        if (tier == HOST_TIER_ZEN5)
        {
            if (forced)
            {
                argv[1] = argv[0];
            }
            result = buster_ld_main(forced ? argc - 1 : argc, forced ? argv + 1 : argv);
        }
        else if (tier == HOST_TIER_V3)
        {
            host_tier_unbuilt("buster-ld");
        }
    }
    return result;
}
