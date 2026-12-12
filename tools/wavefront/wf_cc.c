// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Lean production single-threaded C17 compiler driver for Wavefront Engine (zero test/bench harness, zero libm).
#define BUSTER_WF_ENABLE_TRACE 0
#include "buster/compiler/c_wavefront.c"

static WfEngine eng;

int main(int argc, char** argv)
{
    if (!wf_engine_init(&eng, BUSTER_WF_SLAB_BYTES))
    {
        fprintf(stderr, "fatal error: wavefront engine init failed\n");
        return 1;
    }

    const char* in_files[2048];
    uint32_t in_count = 0u;
    const char* out_path = NULL;
    for (int i = 1; i < argc; i += 1)
    {
        const char* const a = argv[i];
        if (strcmp(a, "-c") == 0 || strcmp(a, "-pipe") == 0 || strcmp(a, "-pthread") == 0 ||
            strcmp(a, "-MMD") == 0 || strcmp(a, "-MD") == 0 || strcmp(a, "-MP") == 0)
        {
            continue;
        }
        else if (strcmp(a, "-nostdinc") == 0)
        {
            eng.pp_nostdinc = true;
        }
        else if (strcmp(a, "-o") == 0 && i + 1 < argc)
        {
            out_path = argv[++i];
        }
        else if (strcmp(a, "--hdr-cache") == 0 && i + 1 < argc)
        {
            eng.hdr_cache_dir = argv[++i];
            eng.hdr_cache_enabled = (eng.hdr_cache_dir != NULL && eng.hdr_cache_dir[0] != '\0');
        }
        else if (strcmp(a, "--no-hdr-cache") == 0)
        {
            eng.hdr_cache_dir = NULL;
            eng.hdr_cache_enabled = false;
        }
        else if (strcmp(a, "--tile-target") == 0 && i + 1 < argc)
        {
            eng.tile_target = (uint32_t)strtoul(argv[++i], NULL, 10);
        }
        else if ((strcmp(a, "-MF") == 0 || strcmp(a, "-MT") == 0 || strcmp(a, "-MQ") == 0 ||
                  strcmp(a, "-x") == 0 || strcmp(a, "--lanes") == 0 || strcmp(a, "--lane-cpus") == 0) &&
                 i + 1 < argc)
        {
            i += 1;
        }
        else if (strncmp(a, "-I", 2u) == 0)
        {
            const char* dir = a[2] != '\0' ? (a + 2) : (i + 1 < argc ? argv[++i] : NULL);
            if (dir != NULL && eng.inc_dir_count < BUSTER_WF_MAX_INC_DIRS) eng.inc_dirs[eng.inc_dir_count++] = dir;
        }
        else if ((strcmp(a, "-isystem") == 0 || strcmp(a, "-iquote") == 0) && i + 1 < argc)
        {
            if (eng.inc_dir_count < BUSTER_WF_MAX_INC_DIRS) eng.inc_dirs[eng.inc_dir_count++] = argv[++i];
        }
        else if (strncmp(a, "-D", 2u) == 0)
        {
            const char* def = a[2] != '\0' ? (a + 2) : (i + 1 < argc ? argv[++i] : NULL);
            if (def != NULL && eng.cli_define_count < BUSTER_WF_MAX_CLI_DEFS) eng.cli_defines[eng.cli_define_count++] = def;
        }
        else if (strncmp(a, "-U", 2u) == 0)
        {
            const char* ud = a[2] != '\0' ? (a + 2) : (i + 1 < argc ? argv[++i] : NULL);
            if (ud != NULL && eng.cli_undef_count < 64u) eng.cli_undefs[eng.cli_undef_count++] = ud;
        }
        else if (strcmp(a, "-include") == 0 && i + 1 < argc)
        {
            if (eng.cli_include_count < 16u) eng.cli_includes[eng.cli_include_count++] = argv[++i];
        }
        else if (strncmp(a, "-std=c", 6u) == 0)
        {
            eng.pp_strict_ansi = true;
        }
        else if (a[0] == '-')
        {
            continue;
        }
        else if (in_count < 2048u)
        {
            in_files[in_count++] = a;
        }
    }
    if (in_count == 0u || (in_count > 1u && out_path != NULL))
    {
        fprintf(stderr, "usage: buster-wf-cc [-nostdinc] [-I dir] [-D NAME[=VAL]] [-U NAME] -c input.c [-o output.o]\n");
        return 1;
    }
    eng.batch_mode = in_count > 1u;

    char obuf[1024];
    for (uint32_t fi = 0u; fi < in_count; fi += 1u)
    {
        if (fi != 0u) wf_engine_reset_warm(&eng);
        const char* dst_o = out_path;
        if (dst_o == NULL)
        {
            const char* slash = strrchr(in_files[fi], '/');
            const char* base = slash != NULL ? slash + 1 : in_files[fi];
            size_t blen = strlen(base);
            if (blen >= 2u && base[blen - 2u] == '.' && base[blen - 1u] == 'c') blen -= 2u;
            snprintf(obuf, sizeof(obuf), "%.*s.o", (int)blen, base);
            dst_o = obuf;
        }
        if (!wf_read_source_into_slab(&eng, in_files[fi]) ||
            !wf_compile_memory(&eng, false) ||
            !wf_write_elf_file(&eng, dst_o))
        {
            fprintf(stderr, "fatal error: wavefront compile failed (%s): %s\n", in_files[fi],
                    eng.fail_reason != NULL ? eng.fail_reason : "memory/io");
            return 1;
        }
    }
    _exit(0);
}
