// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// GNU as as a judge of features for wf_opt_b2_test --exec (#6125). The native code of the generated functions with wide vectors or masks goes
// through GNU objdump and back into GNU as, which gets the features of their target and no other. So an instruction that the target may not
// have stops there, whoever let it through before: the IR's verifier, K-Emit and K-Enc all ask the table of
// compiler/opt/x86_64/mop_vec.h. tests/compiler/opt/b2_native.c includes this file.
#pragma once

// The features that these functions' targets are made of, by the names that GNU as has for them. It has none for LAHF, which nothing uses.
typedef struct B2nFeature B2nFeature;
struct B2nFeature
{
    uint64_t isa;
    const char* arch;
};

static const B2nFeature b2n_features[] = {
    { BUSTER_WF_ISA_SSE3, "sse3" },
    { BUSTER_WF_ISA_SSSE3, "ssse3" },
    { BUSTER_WF_ISA_SSE4_1, "sse4.1" },
    { BUSTER_WF_ISA_SSE4_2 | BUSTER_WF_ISA_CRC32, "sse4.2" },
    { BUSTER_WF_ISA_POPCNT, "popcnt" },
    { BUSTER_WF_ISA_CX16, "cx16" },
    { BUSTER_WF_ISA_AVX, "avx" },
    { BUSTER_WF_ISA_AVX2, "avx2" },
    { BUSTER_WF_ISA_BMI, "bmi" },
    { BUSTER_WF_ISA_BMI2, "bmi2" },
    { BUSTER_WF_ISA_FMA, "fma" },
    { BUSTER_WF_ISA_F16C, "f16c" },
    { BUSTER_WF_ISA_LZCNT, "lzcnt" },
    { BUSTER_WF_ISA_MOVBE, "movbe" },
    { BUSTER_WF_ISA_XSAVE, "xsave" },
    { BUSTER_WF_ISA_AVX512F, "avx512f" },
    { BUSTER_WF_ISA_AVX512BW, "avx512bw" },
    { BUSTER_WF_ISA_AVX512CD, "avx512cd" },
    { BUSTER_WF_ISA_AVX512DQ, "avx512dq" },
    { BUSTER_WF_ISA_AVX512VL, "avx512vl" },
    { BUSTER_WF_ISA_AVX512VBMI, "avx512vbmi" },
    { BUSTER_WF_ISA_AVX512VBMI2, "avx512_vbmi2" },
};

#define BUSTER_B2N_LINES (UINT32_C(1) << 20) // different instructions of one target's code, of which there are 190,000 at most

// The code of a target's functions, one after the other.
typedef struct B2nCode B2nCode;
struct B2nCode
{
    uint8_t* bytes;
    size_t used;
    size_t cap;
    uint32_t funcs;
};

static bool b2n_append(B2nCode* c, const uint8_t* from, uint32_t bytes)
{
    if (c->used + bytes > c->cap)
    {
        c->cap = 2u * (c->used + bytes);
        uint8_t* const more = (uint8_t*)realloc(c->bytes, c->cap);
        free(more == NULL ? c->bytes : NULL);
        c->bytes = more;
    }
    if (c->bytes != NULL)
    {
        memcpy(c->bytes + c->used, from, bytes);
        c->used += bytes;
        c->funcs += 1u;
    }
    return c->bytes != NULL;
}

// The bytes of file DIR/NAME, terminated, or NULL.
static char* b2n_read(const char* dir, const char* name)
{
    char path[256];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    FILE* const f = fopen(path, "r");
    const bool sized = f != NULL && fseek(f, 0, SEEK_END) == 0;
    const long bytes = sized ? ftell(f) : -1;
    char* text = bytes >= 0 && fseek(f, 0, SEEK_SET) == 0 ? (char*)malloc((size_t)bytes + 1u) : NULL;
    if (text != NULL)
    {
        text[fread(text, 1u, (size_t)bytes, f)] = '\0';
    }
    if (f != NULL)
    {
        (void)fclose(f);
    }
    return text;
}

// Runs COMMAND in DIR. False unless it exits with 0.
static bool b2n_shell(const char* dir, const char* command)
{
    char line[512];
    snprintf(line, sizeof(line), "cd '%s' && %s", dir, command);
    (void)fflush(NULL);
    return system(line) == 0;
}

// Writes each instruction of LISTING, objdump's, once to F. Returns how many, or 0 with a line that is none.
static uint32_t b2n_put_lines(FILE* f, char* listing)
{
    uint64_t* const seen = (uint64_t*)calloc(2u * BUSTER_B2N_LINES, sizeof(uint64_t));
    uint32_t count = 0u;
    bool ok = seen != NULL;
    for (char* line = listing; ok && line != NULL && *line != '\0';)
    {
        char* const end = strchr(line, '\n');
        char* const text = end != NULL ? (char*)memmem(line, (size_t)(end - line), ":\t", 2u) : NULL;
        if (text != NULL)
        {
            // Behind # is what a displacement from rip leads to.
            char* stop = (char*)memchr(text, '#', (size_t)(end - text));
            stop = stop != NULL ? stop : end;
            uint64_t hash = UINT64_C(0xCBF29CE484222325);
            for (const char* p = text + 2; p < stop; p += 1)
            {
                hash = (hash ^ (uint8_t)*p) * UINT64_C(0x100000001B3);
            }
            uint32_t at = (uint32_t)(hash >> 32) % (2u * BUSTER_B2N_LINES);
            while (seen[at] != 0u && seen[at] != hash)
            {
                at = (at + 1u) % (2u * BUSTER_B2N_LINES);
            }
            ok = count < BUSTER_B2N_LINES && text[2] != '(';
            if (seen[at] == 0u && ok)
            {
                seen[at] = hash;
                count += 1u;
                *stop = '\0';
                fprintf(f, "%s\n", text + 1);
            }
        }
        line = end != NULL ? end + 1 : NULL;
    }
    free(seen);
    return ok ? count : 0u;
}

// What GNU as says to code C with the features ISA alone: an empty text if it takes it, and NULL if it can't be asked. *LINES counts the
// instructions that it got.
static char* b2n_ask_as(const char* dir, const B2nCode* c, uint64_t isa, uint32_t* lines)
{
    char path[256];
    snprintf(path, sizeof(path), "%s/code.bin", dir);
    FILE* const code = fopen(path, "w");
    bool ok = code != NULL && fwrite(c->bytes, 1u, c->used, code) == c->used;
    ok = code != NULL && fclose(code) == 0 && ok && b2n_shell(dir, "objdump -D -b binary -m i386:x86-64 --no-show-raw-insn code.bin > code.dis");
    char* const listing = ok ? b2n_read(dir, "code.dis") : NULL;
    snprintf(path, sizeof(path), "%s/code.s", dir);
    FILE* const text = listing != NULL ? fopen(path, "w") : NULL;
    uint64_t named = BUSTER_WF_ISA_SSE2 | BUSTER_WF_ISA_LAHF_SAHF;
    *lines = 0u;
    if (text != NULL)
    {
        fprintf(text, "\t.arch generic64\n");
        for (uint32_t k = 0u; k < sizeof(b2n_features) / sizeof(b2n_features[0]); k += 1u)
        {
            if ((b2n_features[k].isa & ~isa) == 0u)
            {
                fprintf(text, "\t.arch .%s\n", b2n_features[k].arch);
                named |= b2n_features[k].isa;
            }
        }
        *lines = b2n_put_lines(text, listing);
        ok = fclose(text) == 0 && *lines != 0u && named == isa;
    }
    free(listing);
    // It exits with 1 for a line that it refuses, and the file has all that it says.
    ok = ok && text != NULL && b2n_shell(dir, "{ as -o /dev/null code.s > code.said 2>&1; [ $? -le 1 ]; }");
    return ok ? b2n_read(dir, "code.said") : NULL;
}

// Whether function FI has none of the instructions that a builtin asks for, which are in code for other targets as well.
static bool b2n_has_no_builtin(const WfOptFunc* fn)
{
    bool none = true;
    for (uint32_t i = 0u; i < fn->inst_count && none; i += 1u)
    {
        none = fn->insts[i].op < WF_IR_OP_X86_UN || fn->insts[i].op > WF_IR_OP_X86_SYS;
    }
    return none;
}

static bool b2n_host_has_isa(const B2nNative* n, uint64_t isa)
{
    return ((isa & BUSTER_WF_ISA_AVX512F) == 0u || n->has_avx512) &&
           ((isa & BUSTER_WF_ISA_AVX512VBMI) == 0u || n->has_avx512vbmi) &&
           ((isa & BUSTER_WF_ISA_AVX512VBMI2) == 0u || n->has_avx512vbmi2);
}

// Every target of a function with wide vectors or masks, and what code for one must not have.
static bool b2n_check_features(const B2nNative* n)
{
    enum
    {
        TARGETS = 4,
        PLANTED = 3,
    };
    static const struct
    {
        const char* name;
        uint64_t isa;
        uint64_t needs;
        const char* refused;
    } planted[PLANTED] = {
        { "compress_b_64_live", BUSTER_WF_ISA_MASK_V4, BUSTER_WF_ISA_AVX512F | BUSTER_WF_ISA_AVX512VBMI2, "vpcompressb" },
        { "load_d_16_live", BUSTER_WF_ISA_MASK_V3, BUSTER_WF_ISA_AVX512F, "vmovdqu32" },
        { "perm.b_v128x_lives", BUSTER_WF_ISA_MASK_V4, BUSTER_WF_ISA_AVX512F | BUSTER_WF_ISA_AVX512VBMI, "vpermb" },
    };
    const uint64_t targets[TARGETS] = {
        BUSTER_WF_ISA_MASK_V3,
        BUSTER_WF_ISA_MASK_V4,
        BUSTER_WF_ISA_MASK_V4 | BUSTER_WF_ISA_AVX512VBMI2,
        BUSTER_WF_ISA_MASK_V4 | BUSTER_WF_ISA_AVX512VBMI,
    };
    const uint64_t t0 = b2x_now_ns();
    const char* const tmp = getenv("TMPDIR");
    char dir[160];
    const int named = snprintf(dir, sizeof(dir), "%s/wf_opt_b2_as.XXXXXX", tmp != NULL && tmp[0] != '\0' ? tmp : "/tmp");
    bool ok = named > 0 && (size_t)named < sizeof(dir) && mkdtemp(dir) != NULL;
    uint32_t others = 0u;
    B2nCode code[TARGETS + PLANTED];
    memset(code, 0, sizeof(code));
    for (uint32_t c = 0u; c < n->suite.gen.count && ok; c += 1u)
    {
        const uint32_t fi = b2n_func_of(n, c);
        const WfOptFunc* const fn = &n->suite.mod.funcs[fi];
        const B2nFunc* const f = &n->funcs[B2N_TARGET_FULL][fi];
        // One beside wide values has the same loads and stores of them as others.
        if ((fn->isa & BUSTER_WF_ISA_AVX) != 0u && f->refused == NULL && n->beside[fi] == 0u && b2n_has_no_builtin(fn))
        {
            uint32_t t = 0u;
            while (t < TARGETS && targets[t] != fn->isa)
            {
                t += 1u;
            }
            others += t == TARGETS ? 1u : 0u;
            ok = t == TARGETS || b2n_append(&code[t], n->block + f->at, f->code);
            for (uint32_t k = 0u; k < PLANTED && ok; k += 1u)
            {
                ok = strcmp(n->suite.gen.cases[c].name, planted[k].name) != 0 || b2n_append(&code[TARGETS + k], n->block + f->at, f->code);
            }
        }
    }
    ok = ok && others == 0u;
    for (uint32_t k = 0u; k < TARGETS + PLANTED && ok; k += 1u)
    {
        const bool plants = k >= TARGETS;
        const uint32_t plant = plants ? k - TARGETS : 0u;
        const uint64_t isa = plants ? planted[plant].isa : targets[k];
        const uint64_t needs = plants ? planted[plant].needs : targets[k];
        if (!b2n_host_has_isa(n, needs))
        {
            printf("[exec] GNU as SKIP %s for %#llx (processor lacks required AVX-512 feature)\n",
                   plants ? planted[plant].refused : "target", (unsigned long long)isa);
            continue;
        }
        uint32_t lines = 0u;
        char* const said = code[k].used != 0u ? b2n_ask_as(dir, &code[k], isa, &lines) : NULL;
        const bool taken = said != NULL && said[0] == '\0';
        const bool refused = said != NULL && !taken;
        ok = plants ? refused && strstr(said, planted[plant].refused) != NULL : taken;
        if (plants)
        {
            printf("[exec]   planted for %#llx: %s, which GNU as %s\n", (unsigned long long)isa, planted[plant].refused, refused ? "refuses" : "takes");
        }
        else
        {
            printf("[exec] GNU as %s the code of %u functions for %#llx, %u different instructions\n", taken ? "takes" : "refuses", code[k].funcs, (unsigned long long)isa, lines);
        }
        if (!ok)
        {
            fprintf(stderr, "[exec] FAIL: GNU as, asked with the features %#llx: %.1500s\n", (unsigned long long)isa, said != NULL ? said : "objdump or as doesn't run, or the code isn't there");
        }
        free(said);
    }
    for (uint32_t k = 0u; k < TARGETS + PLANTED; k += 1u)
    {
        free(code[k].bytes);
    }
    char clean[200];
    snprintf(clean, sizeof(clean), "rm -rf -- '%s'", dir);
    ok = ok && b2n_shell("/", clean);
    if (others != 0u)
    {
        fprintf(stderr, "[exec] FAIL: %u functions are for targets that b2n_check_features doesn't know\n", others);
    }
    printf("[exec] features: %.0f ms\n", (double)(b2x_now_ns() - t0) / 1e6);
    return ok;
}
