// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

//
// The direct path's executable benchmark: what executable_write costs on generated programs, phase by phase, against
// the file write's floor; and the kernels it rests on: the patch kernel and the variants measured against it, and the
// build ID's chunk hash.
//
// Usage: build/compiler benchmark-executable [--directory PATH] [--functions LIST] [--lanes N] [--seed N]
//                                            [--only kernels|hash|links|dynamic|static|static-pie|shared]
//                                            [--tls control|general|local|imported (with --only dynamic or shared)]
//                                            [--after-scalar MS]
//
// Run it under the 9700X's lock pinned to one CPU (taskset -c 2 ...), or with --lanes N to N CPUs, one per core
// (taskset -c 0-7 for 8), since the lanes' threads keep the affinity they start with. Each figure is a median:
//   - Kernels: S + A - P into PC32 fields, on the document's three sizes (64 KB of code with 2,000 fixups and 10,000
//     targets, 1 MB with 30,000 and 100,000, 64 MB with 2 million and 1 million: fields sorted, one per stride at a random
//     place in it, random targets), for executable_patch_pc32 and the variants: a branch on the kind per fixup, the
//     checked path (executable_patch_other), 64-bit targets, and AVX-512 gathers of 8 64-bit or 16 32-bit targets with
//     scalar stores or scatters. Every variant's bytes are checked against executable_patch_pc32's first.
//   - Hash: the chunk hash of 256 KB in L2, whole and in pieces of 4 KB and of 100 bytes, and of 64 MB.
//   - Links: for each --functions (executable_benchmark_functions by default: about the sizes of hello world, the test
//     defaults, tcc and the document's 46 MB synth), a generated program written into --directory (TMPDIR or /tmp by
//     default) by a group of --lanes lanes (1 by default), which runs every write of the command: over the file from
//     the previous run (in place), and as a new file (removed before each run, outside the time); each phase of
//     executable_write, and the total; then the floor, a pwrite of as many bytes from memory, in place and new; and
//     with one lane, executable_patch_range over the program's atoms, with every kind in its mix, and the unwind
//     tables' passes (executable_benchmark_unwind). Then the same sizes as programs that call
//     libc, bound against the system's runtime (runtime.c and bind.c) and written as dynamic PIEs, the same way (--only
//     dynamic for these alone), and again with a probe per worker: a control without TLS, then a general-dynamic, a
//     local-dynamic and an imported general-dynamic TLS access, which the writer relaxes (#515: to local-exec, and to
//     initial-exec for libc.so.6's errno; one of them alone with --tls); bound against its static runtime (runtime_import_static) and written as static
//     executables (--only static); bound against the static PIE's runtime (runtime_import_static_pie) and written
//     as static PIEs (--only static-pie); and generated as shared libraries (LinkProgramOptions.shared), bound against
//     the shared library's runtime (runtime_import_shared) and written as shared libraries (--only shared). Every
//     kind's GOT relaxation takes the forms it writes, so that a write over them again writes the same file.
// Before its first row it keeps the core busy for 10 ms (executable_benchmark_ramp), so that every row runs at the
// clock the core reaches. The lane group's startup and shutdown are outside the write timings. --only kernels and
// --only hash need no group. The exit status is 1 if the arguments are invalid, the lanes don't start, a variant's
// bytes differ, the runtime doesn't import, or a link fails.

#include "buster/compiler/test_paths.h"
#include "host_isa.h"
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

// OS-dependent includes
#include <time.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <dlfcn.h>
#include <elf.h>

typedef struct String8 String8;
struct String8
{
    char* pointer;
    uint64_t length;
};

#include "buster/compiler/lane.c"
// The encoder's batch widths and the variants it measures, which only its own benchmark and tests call.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#include "buster/compiler/x86_64_encoder.c"
#pragma clang diagnostic pop
#include "buster/compiler/link.c"
#include "buster/compiler/link_program.c"
// The runtimes, each imported once, and binding, for the dynamic PIEs and the static executables with libc; the
// import's relocation types are the object writer's.
#include "buster/compiler/object_writer.c"
#include "buster/compiler/import.c"
#include "buster/compiler/runtime.c"
#include "buster/compiler/bind.c"
#include "buster/compiler/executable.c"
#include "buster/compiler/dynamic.c"

#define BUSTER_EXECUTABLE_BENCHMARK_PATH_BYTES 512
// Binding's arrays, for a program that calls libc.
#define BUSTER_EXECUTABLE_BENCHMARK_BIND_BYTES (1ull << 30)
#define BUSTER_EXECUTABLE_BENCHMARK_MAX_PROGRAMS 16
#define BUSTER_EXECUTABLE_BENCHMARK_TLS_OBJECTS 64
// The kernels' and the hash's figures are medians of this many runs.
#define BUSTER_EXECUTABLE_BENCHMARK_RUNS 11
// The links': this many runs after a warm-up, or BUSTER_EXECUTABLE_BENCHMARK_LARGE_RUNS for outputs past
// BUSTER_EXECUTABLE_BENCHMARK_LARGE_BYTES.
#define BUSTER_EXECUTABLE_BENCHMARK_LINK_RUNS 41
#define BUSTER_EXECUTABLE_BENCHMARK_LARGE_RUNS 11
#define BUSTER_EXECUTABLE_BENCHMARK_LARGE_BYTES (4ull << 20)
#define BUSTER_EXECUTABLE_BENCHMARK_MAX_RUNS 41
// The core's clock (#4481): on the 9700X a core that was idle runs the process's first work at its base clock, 3.8 GHz,
// for 0.1 ms to past 0.8 ms, and then at up to 5.58 GHz. --only references' first row, 11 runs of about 70 us, read
// 16.7 ns a block instead of 11.4 in the processes whose step came after its sixth run: 18 of 44, and 3 to 8 of 15 in
// #3454's gates. With the core kept busy for 2 or 5 ms first, 24 processes of 24 read 11.3 to 11.5, and with this ramp
// 44 of 44. The benchmark keeps it busy for 10 ms before its first row, by slices of a chain of dependent multiplies,
// scalar on purpose: their time follows the clock alone (21.1 us a slice at the start, 14.4 at the end).
#define BUSTER_EXECUTABLE_BENCHMARK_RAMP_NS 10000000ull
#define BUSTER_EXECUTABLE_BENCHMARK_RAMP_MULTIPLIES 20000
// Workers: a program the size of hello world's output, the test defaults', tcc's (440 KB) and synth's (46 MB).
static const uint32_t executable_benchmark_functions[] = { 1, 64, 2000, 180000 };

static int executable_benchmark_compare(const void* a, const void* b)
{
    const uint64_t x = *(const uint64_t*)a;
    const uint64_t y = *(const uint64_t*)b;
    return (x > y) - (x < y);
}

static double executable_benchmark_median(uint64_t* values, uint64_t count)
{
    qsort(values, count, sizeof(uint64_t), executable_benchmark_compare);
    return (double)values[count / 2];
}

// splitmix64.
static uint64_t executable_benchmark_random(uint64_t* state)
{
    *state += 0x9E3779B97F4A7C15ull;
    uint64_t x = *state;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}

static void* executable_benchmark_map(uint64_t size)
{
    void* result = mmap(0, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (result != MAP_FAILED)
    {
        madvise(result, size, MADV_HUGEPAGE);
        memset(result, 0, size);
    }
    return result != MAP_FAILED ? result : 0;
}

// ---------------------------------------------------------------------------------------------------------------------
// Kernels
//
// The variants of patching PC32 fields, on one buffer at image offset `address`: the field offsets, targets and addends
// are the fixup columns, and the targets' image offsets 32-bit (`reference`) or 64-bit (`reference64`).

typedef struct ExecutableBenchmarkFixups ExecutableBenchmarkFixups;
struct ExecutableBenchmarkFixups
{
    uint32_t* offsets;
    SymbolId* targets;
    int32_t* addends;
    uint8_t* kinds;
    uint64_t count;
    uint32_t* reference;
    uint64_t* reference64;
    uint32_t* got_slots;
    uint64_t* sizes;
};

typedef enum ExecutableBenchmarkVariant
{
    EXECUTABLE_BENCHMARK_PC32,
    EXECUTABLE_BENCHMARK_KINDS,
    EXECUTABLE_BENCHMARK_CHECKED,
    EXECUTABLE_BENCHMARK_SCALAR64,
    EXECUTABLE_BENCHMARK_GATHER8_SCALAR,
    EXECUTABLE_BENCHMARK_GATHER8_SCATTER,
    EXECUTABLE_BENCHMARK_GATHER16_SCATTER,
    EXECUTABLE_BENCHMARK_VARIANTS,
} ExecutableBenchmarkVariant;

static const char* const executable_benchmark_variant_names[EXECUTABLE_BENCHMARK_VARIANTS] = {
    "executable_patch_pc32",
    "a branch on the kind",
    "checked (patch_other)",
    "64-bit targets",
    "gather 8, scalar stores",
    "gather 8, scatter",
    "gather 16, scatter",
};

static ExecutablePatch executable_benchmark_patch(const ExecutableBenchmarkFixups* fixups, bool checked)
{
    static const int64_t wide_addends[1] = { 0 };
    ExecutablePatch result = {
        .offsets = fixups->offsets,
        .targets = fixups->targets,
        .addends = fixups->addends,
        .kinds = fixups->kinds,
        .wide_addends = wide_addends,
        .reference = fixups->reference,
        .got_slots = fixups->got_slots,
        .sizes = fixups->sizes,
        .base = BUSTER_EXECUTABLE_BASE,
        .got = 0,
        .checked = checked,
    };
    return result;
}

// One branch per fixup on its kind: CALL and PC32 inline, the others through executable_patch_other.
__attribute__((noinline)) static void executable_benchmark_kinds(const ExecutablePatch* patch, uint8_t* bytes, uint32_t address, uint64_t count)
{
    const ExecutablePatch local = *patch;
    for (FixupId i = 0; i < count; i += 1)
    {
        const uint8_t kind = local.kinds[i];
        if (BUSTER_LIKELY(kind == BUSTER_LINK_FIXUP_CALL || kind == BUSTER_LINK_FIXUP_PC32))
        {
            const uint32_t value = local.reference[local.targets[i]] + (uint32_t)local.addends[i] - (address + local.offsets[i]);
            memcpy(bytes + local.offsets[i], &value, sizeof(value));
        }
        else
        {
            executable_patch_other(local, bytes, address, 0, count, i);
        }
    }
}

// 64-bit targets: S + A - P in 64 bits, its int32 range checked into an OR. The variants keep the columns in locals,
// as executable_patch_pc32 does, since each store to the bytes would otherwise make the loop reload them.
__attribute__((noinline)) static uint64_t executable_benchmark_scalar64(const ExecutableBenchmarkFixups* fixups, uint8_t* bytes, uint64_t address, uint64_t begin)
{
    const uint32_t* offsets = fixups->offsets;
    const SymbolId* targets = fixups->targets;
    const int32_t* addends = fixups->addends;
    const uint64_t* reference64 = fixups->reference64;
    const uint64_t count = fixups->count;
    uint64_t overflow = 0;
    for (uint64_t i = begin; i < count; i += 1)
    {
        const int64_t value = (int64_t)(reference64[targets[i]] + (uint64_t)(int64_t)addends[i] - (address + offsets[i]));
        overflow |= (uint64_t)(value - (int32_t)value);
        const int32_t narrow = (int32_t)value;
        memcpy(bytes + offsets[i], &narrow, sizeof(narrow));
    }
    return overflow;
}

// vpgatherdq of 8 targets, the range checked by narrowing and widening back, and scalar stores (or with `scatter`, a
// vpscatterdd: the fields are disjoint, so the order of the scatter's stores doesn't matter).
__attribute__((noinline)) static uint64_t executable_benchmark_gather8(const ExecutableBenchmarkFixups* fixups, uint8_t* bytes, uint64_t address, bool scatter)
{
    const uint32_t* offset_column = fixups->offsets;
    const SymbolId* target_column = fixups->targets;
    const int32_t* addend_column = fixups->addends;
    const uint64_t* reference64 = fixups->reference64;
    const uint64_t count = fixups->count;
    __m512i overflow = _mm512_setzero_si512();
    const __m512i base = _mm512_set1_epi64((long long)address);
    uint64_t i = 0;
    for (; i + 8 <= count; i += 8)
    {
        const __m256i offsets = _mm256_loadu_si256((const __m256i*)(offset_column + i));
        const __m256i targets = _mm256_loadu_si256((const __m256i*)(target_column + i));
        const __m512i addends = _mm512_cvtepi32_epi64(_mm256_loadu_si256((const __m256i*)(addend_column + i)));
        const __m512i symbols = _mm512_i32gather_epi64(targets, (const void*)reference64, 8);
        const __m512i places = _mm512_add_epi64(base, _mm512_cvtepu32_epi64(offsets));
        const __m512i value = _mm512_sub_epi64(_mm512_add_epi64(symbols, addends), places);
        const __m256i narrow = _mm512_cvtepi64_epi32(value);
        overflow = _mm512_or_si512(overflow, _mm512_xor_si512(_mm512_cvtepi32_epi64(narrow), value));
        if (scatter)
        {
            _mm512_mask_i32scatter_epi32(bytes, 0xff, _mm512_castsi256_si512(offsets), _mm512_castsi256_si512(narrow), 1);
        }
        else
        {
            uint32_t lane_offsets[8];
            uint32_t lane_values[8];
            _mm256_storeu_si256((__m256i*)lane_offsets, offsets);
            _mm256_storeu_si256((__m256i*)lane_values, narrow);
            for (uint32_t j = 0; j < 8; j += 1)
            {
                memcpy(bytes + lane_offsets[j], &lane_values[j], sizeof(uint32_t));
            }
        }
    }
    return executable_benchmark_scalar64(fixups, bytes, address, i) | (uint64_t)_mm512_reduce_or_epi64(overflow);
}

// vpgatherdd of 16 32-bit targets and a vpscatterdd, without a range check, as executable_patch_pc32.
__attribute__((noinline)) static void executable_benchmark_gather16(const ExecutableBenchmarkFixups* fixups, const ExecutablePatch* patch, uint8_t* bytes, uint32_t address)
{
    const uint32_t* offset_column = fixups->offsets;
    const SymbolId* target_column = fixups->targets;
    const int32_t* addend_column = fixups->addends;
    const uint32_t* reference = fixups->reference;
    const uint64_t count = fixups->count;
    const __m512i base = _mm512_set1_epi32((int)address);
    uint64_t i = 0;
    for (; i + 16 <= count; i += 16)
    {
        const __m512i offsets = _mm512_loadu_si512(offset_column + i);
        const __m512i symbols = _mm512_i32gather_epi32(_mm512_loadu_si512(target_column + i), (const void*)reference, 4);
        const __m512i value = _mm512_sub_epi32(_mm512_add_epi32(symbols, _mm512_loadu_si512(addend_column + i)), _mm512_add_epi32(base, offsets));
        _mm512_i32scatter_epi32(bytes, offsets, value, 1);
    }
    executable_patch_pc32(patch, bytes, address, (FixupId)i, (FixupId)count);
}

static void executable_benchmark_variant(ExecutableBenchmarkVariant variant, const ExecutableBenchmarkFixups* fixups, uint8_t* bytes, uint32_t address)
{
    const ExecutablePatch patch = executable_benchmark_patch(fixups, variant == EXECUTABLE_BENCHMARK_CHECKED);
    switch (variant)
    {
        case EXECUTABLE_BENCHMARK_PC32:
            executable_patch_pc32(&patch, bytes, address, 0, (FixupId)fixups->count);
            break;
        case EXECUTABLE_BENCHMARK_KINDS:
            executable_benchmark_kinds(&patch, bytes, address, fixups->count);
            break;
        case EXECUTABLE_BENCHMARK_CHECKED:
            executable_patch_range(&patch, bytes, address, 0, (FixupId)fixups->count);
            break;
        case EXECUTABLE_BENCHMARK_SCALAR64:
            executable_benchmark_scalar64(fixups, bytes, address, 0);
            break;
        case EXECUTABLE_BENCHMARK_GATHER8_SCALAR:
            executable_benchmark_gather8(fixups, bytes, address, false);
            break;
        case EXECUTABLE_BENCHMARK_GATHER8_SCATTER:
            executable_benchmark_gather8(fixups, bytes, address, true);
            break;
        default:
            executable_benchmark_gather16(fixups, &patch, bytes, address);
            break;
    }
}

// The document's synthetic case: `count` PC32 fixups in `size` bytes, one per stride at a random place in it, to
// `targets` random targets in the image. Returns whether every variant wrote executable_patch_pc32's bytes.
static bool executable_benchmark_kernel_case(uint64_t size, uint64_t count, uint64_t targets, uint32_t repeats, uint64_t* state)
{
    ExecutableBenchmarkFixups fixups = {
        .offsets = executable_benchmark_map(count * sizeof(uint32_t)),
        .targets = executable_benchmark_map(count * sizeof(SymbolId)),
        .addends = executable_benchmark_map(count * sizeof(int32_t)),
        .kinds = executable_benchmark_map(count),
        .count = count,
        .reference = executable_benchmark_map(targets * sizeof(uint32_t)),
        .reference64 = executable_benchmark_map(targets * sizeof(uint64_t)),
        .got_slots = executable_benchmark_map(targets * sizeof(uint32_t)),
        .sizes = executable_benchmark_map(targets * sizeof(uint64_t)),
    };
    uint8_t* bytes = executable_benchmark_map(size + 64);
    uint8_t* expected = executable_benchmark_map(size + 64);
    bool result = fixups.offsets != 0 && fixups.targets != 0 && fixups.addends != 0 && fixups.kinds != 0 && fixups.reference != 0 && fixups.reference64 != 0 &&
                  fixups.got_slots != 0 && fixups.sizes != 0 && bytes != 0 && expected != 0;
    const uint32_t address = 0x1000;
    if (result)
    {
        for (uint64_t t = 0; t < targets; t += 1)
        {
            fixups.reference[t] = (uint32_t)(executable_benchmark_random(state) % (size + (1u << 20)));
            fixups.reference64[t] = fixups.reference[t];
        }
        const uint64_t stride = size / count;
        for (uint64_t i = 0; i < count; i += 1)
        {
            const uint64_t random = executable_benchmark_random(state);
            fixups.offsets[i] = (uint32_t)(i * stride + random % (stride - 4));
            fixups.targets[i] = (SymbolId)((random >> 24) % targets);
            fixups.addends[i] = -4 - (int32_t)((random >> 60) & 1);
            fixups.kinds[i] = (random >> 61) & 1 ? BUSTER_LINK_FIXUP_CALL : BUSTER_LINK_FIXUP_PC32;
        }
        executable_benchmark_variant(EXECUTABLE_BENCHMARK_PC32, &fixups, expected, address);
        printf("  %llu KB, %llu fixups, %llu targets:\n", (unsigned long long)(size >> 10), (unsigned long long)count, (unsigned long long)targets);
    }
    for (uint32_t variant = 0; result && variant < EXECUTABLE_BENCHMARK_VARIANTS; variant += 1)
    {
        memset(bytes, 0, size);
        executable_benchmark_variant(variant, &fixups, bytes, address);
        const bool same = memcmp(bytes, expected, size) == 0;
        uint64_t times[BUSTER_EXECUTABLE_BENCHMARK_RUNS];
        for (uint32_t run = 0; run < BUSTER_EXECUTABLE_BENCHMARK_RUNS; run += 1)
        {
            const uint64_t begin = executable_now();
            for (uint32_t repeat = 0; repeat < repeats; repeat += 1)
            {
                executable_benchmark_variant(variant, &fixups, bytes, address);
                __asm__ volatile("" ::: "memory");
            }
            times[run] = executable_now() - begin;
        }
        const double nanoseconds = executable_benchmark_median(times, BUSTER_EXECUTABLE_BENCHMARK_RUNS) / repeats / (double)count;
        printf("    %-26s %6.3f ns per fixup%s\n", executable_benchmark_variant_names[variant], nanoseconds, same ? "" : "  DIFFERENT BYTES");
        result = same;
    }
    return result;
}

// Whether fixup `fixup` of a program is a load or a call through the GOT that relaxes, by `relaxable`'s bit of its
// target (executable_relaxes's rule).
static bool executable_benchmark_relaxes(const Link* link, const uint64_t* relaxable, FixupId fixup)
{
    const uint8_t kind = link->fixups.kind[fixup];
    const SymbolId target = link->fixups.target[fixup];
    const bool loads = kind == BUSTER_LINK_FIXUP_CALL_GOT || kind == BUSTER_LINK_FIXUP_LOAD_GOT;
    return loads && link->fixups.addend[fixup] == -4 && (relaxable[target / 64] >> (target % 64) & 1) != 0;
}

// Puts back a written program's relaxed loads and calls through the GOT as the code generator wrote them, from the
// forms the relaxation wrote: addr32 call (67 e8) as call [rip + slot] (ff 15), jmp (e9) as jmp [rip + slot] (ff 25),
// and lea (8d) as mov (8b); the fields, which the relaxation writes, are left as they are.
static void executable_benchmark_unrelax(Link* link, const uint64_t* relaxable)
{
    for (AtomId atom = 1; atom < link->atoms.count; atom += 1)
    {
        uint8_t* bytes = link->atoms.bytes[atom];
        const FixupId first = link->atoms.fixup_begin[atom];
        for (FixupId fixup = first; fixup < first + link->atoms.fixup_count[atom]; fixup += 1)
        {
            const uint32_t offset = link->fixups.offset[fixup];
            const bool relaxes = executable_benchmark_relaxes(link, relaxable, fixup);
            if (relaxes && link->fixups.kind[fixup] == BUSTER_LINK_FIXUP_LOAD_GOT)
            {
                bytes[offset - 2] = 0x8b;
            }
            else if (relaxes)
            {
                const bool jump = bytes[offset - 2] == 0xe9;
                bytes[offset - 2] = 0xff;
                bytes[offset - 1] = jump ? 0x25 : 0x15;
            }
        }
    }
}

// executable_patch_range over every atom of a generated program, as executable_write's chunks run it: the mix of kinds
// a program has, three ways. Without relaxation, every load and call through the GOT reading its slot, as before #85
// relaxed them in every executable; relaxing them (to the symbols of relocation class RELATIVE that aren't IFUNCs,
// executable_mark_relaxable's) from the instructions as the code generator writes them, put back before each run
// outside the time (executable_benchmark_unrelax), as a link's are; and relaxing them again over the forms the
// relaxation wrote, as each of this benchmark's writes after the first does. The program has been written once, so its
// layout columns are filled; the last way leaves the bytes as the write left them.
static void executable_benchmark_program_kernel(Link* link, uint64_t got)
{
    uint64_t* relaxable = calloc(link->symbols.count / 64 + 1, sizeof(uint64_t));
    for (SymbolId symbol = 1; relaxable != 0 && symbol < link->symbols.count; symbol += 1)
    {
        const bool image = executable_relocation_class(link, symbol, false) == BUSTER_EXECUTABLE_RELOCATION_RELATIVE && !executable_is_ifunc(link, symbol);
        relaxable[symbol / 64] |= image ? 1ull << (symbol % 64) : 0;
    }
    uint64_t others = 0;
    uint64_t relaxed = 0;
    for (FixupId fixup = 1; relaxable != 0 && fixup < link->fixups.count; fixup += 1)
    {
        const uint8_t kind = link->fixups.kind[fixup];
        others += kind != BUSTER_LINK_FIXUP_CALL && kind != BUSTER_LINK_FIXUP_PC32 ? 1 : 0;
        relaxed += executable_benchmark_relaxes(link, relaxable, fixup) ? 1 : 0;
    }
    double nanoseconds[3] = { 0 };
    for (uint32_t way = 0; relaxable != 0 && way < 3; way += 1)
    {
        const ExecutablePatch patch = {
            .offsets = link->fixups.offset,
            .targets = link->fixups.target,
            .addends = link->fixups.addend,
            .kinds = link->fixups.kind,
            .wide_addends = link->fixups.wide_addends,
            .reference = link->symbols.reference,
            .got_slots = link->symbols.got_slot,
            .sizes = link->symbols.size,
            .base = BUSTER_EXECUTABLE_BASE,
            .got = got,
            .relaxable = way != 0 ? relaxable : 0,
            .checked = false,
        };
        uint64_t times[BUSTER_EXECUTABLE_BENCHMARK_RUNS];
        for (uint32_t run = 0; run < BUSTER_EXECUTABLE_BENCHMARK_RUNS; run += 1)
        {
            if (way == 1)
            {
                executable_benchmark_unrelax(link, relaxable);
            }
            const uint64_t begin = executable_now();
            for (AtomId atom = 1; atom < link->atoms.count; atom += 1)
            {
                const FixupId first = link->atoms.fixup_begin[atom];
                executable_patch_range(&patch, link->atoms.bytes[atom], (uint32_t)link->atoms.address[atom], first, first + link->atoms.fixup_count[atom]);
            }
            times[run] = executable_now() - begin;
        }
        nanoseconds[way] = executable_benchmark_median(times, BUSTER_EXECUTABLE_BENCHMARK_RUNS) / (double)(link->fixups.count - 1);
    }
    const uint64_t count = link->fixups.count - 1;
    printf("  a generated program: %llu fixups in %u atoms, %.1f%% of other kinds, %llu loads and calls through the GOT that relax: %.3f ns per fixup relaxing "
           "them from the code generator's instructions, %.3f over relaxed bytes, %.3f without relaxing them\n",
           (unsigned long long)count, link->atoms.count - 1, 100.0 * (double)others / (double)count, (unsigned long long)relaxed, nanoseconds[1], nanoseconds[2],
           nanoseconds[0]);
    free(relaxable);
}

// The unwind tables' passes over a generated program's .eh_frame atoms, as executable_write runs them on one lane, the
// program written once so that its references are filled: the FDEs counted, each walked atom's marks of the fixups
// that are its FDEs' kept as the count leaves them, then their table entries from the fixups; and the sorted check of
// the table.
static void executable_benchmark_unwind(Link* link, Arena* arena)
{
    const uint64_t mark = arena->length;
    uint64_t fdes = 0;
    uint64_t frame_atoms = 0;
    uint64_t words = 0;
    for (AtomId atom = 1; atom < link->atoms.count; atom += 1)
    {
        const bool frames = link->atoms.class[atom] == BUSTER_LINK_CLASS_EH_FRAME;
        frame_atoms += frames ? 1 : 0;
        words += frames ? (uint64_t)link->atoms.fixup_count[atom] + 1 : 0;
    }
    // Each atom's FDEs, with BUSTER_EXECUTABLE_FRAMES_WALKED for one with marks, as executable_count_frames keeps them.
    uint32_t* counts = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, frame_atoms + 1);
    uint8_t* marks = BUSTER_ARENA_PUSH_ARRAY(arena, uint8_t, words + 1);
    bool room = counts != 0 && marks != 0;
    uint64_t frame = 0;
    uint64_t used = 0;
    // The CIEs found indexable, which a lane keeps over its share of the atoms: each pass over them starts without any.
    ExecutableCieCache cache = { 0 };
    for (AtomId atom = 1; room && atom < link->atoms.count; atom += 1)
    {
        if (link->atoms.class[atom] == BUSTER_LINK_CLASS_EH_FRAME)
        {
            bool plain = false;
            const uint32_t count = executable_eh_frame(link, atom, marks + used, &plain, &cache);
            counts[frame] = (count != UINT32_MAX ? count : 0) | (plain ? 0 : BUSTER_EXECUTABLE_FRAMES_WALKED);
            used += plain ? 0 : (uint64_t)link->atoms.fixup_count[atom] + 1;
            fdes += count != UINT32_MAX ? count : 0;
            frame += 1;
        }
    }
    uint8_t* bytes = room ? arena_push(arena, BUSTER_EXECUTABLE_EH_FRAME_HDR_BYTES + 8 * fdes, 8) : 0;
    int32_t* table = bytes != 0 ? (int32_t*)(bytes + BUSTER_EXECUTABLE_EH_FRAME_HDR_BYTES) : 0;
    static const char* const names[] = { "count", "entries" };
    for (uint32_t way = 0; table != 0 && way < BUSTER_ARRAY_LENGTH(names); way += 1)
    {
        const bool entries = way == 1;
        uint64_t times[BUSTER_EXECUTABLE_BENCHMARK_RUNS];
        uint64_t found = 0;
        // Each run passes over the atoms enough times for about 4,096 FDEs, so that a small program's few take longer than
        // the clock's resolution.
        const uint64_t repeats = fdes != 0 && fdes < 4096 ? 4096 / fdes : 1;
        for (uint32_t run = 0; run < BUSTER_EXECUTABLE_BENCHMARK_RUNS; run += 1)
        {
            const uint64_t begin = executable_now();
            for (uint64_t repeat = 0; repeat < repeats; repeat += 1)
            {
                found = 0;
                frame = 0;
                used = 0;
                if (!entries)
                {
                    cache = (ExecutableCieCache){ 0 };
                }
                for (AtomId atom = 1; atom < link->atoms.count; atom += 1)
                {
                    if (link->atoms.class[atom] == BUSTER_LINK_CLASS_EH_FRAME)
                    {
                        // The count, the marks written again; or the entries from the fixups, by the marks of an atom that
                        // has them (none of a generated program's has).
                        const bool walked = (counts[frame] & BUSTER_EXECUTABLE_FRAMES_WALKED) != 0;
                        uint32_t count = counts[frame] & ~BUSTER_EXECUTABLE_FRAMES_WALKED;
                        bool plain = false;
                        if (!entries)
                        {
                            count = executable_eh_frame(link, atom, marks + used, &plain, &cache);
                        }
                        else if (!executable_eh_frame_entries(link, atom, count, walked ? marks + used : 0, table + 2 * found, 0, link->atoms.address[atom]))
                        {
                            count = 0;
                        }
                        used += walked ? (uint64_t)link->atoms.fixup_count[atom] + 1 : 0;
                        found += count != UINT32_MAX ? count : 0;
                        frame += 1;
                    }
                }
            }
            times[run] = executable_now() - begin;
        }
        printf("  unwind tables, %-16s %8.3f ns per FDE (%llu FDEs in %llu atoms)%s\n", names[way], executable_benchmark_median(times, BUSTER_EXECUTABLE_BENCHMARK_RUNS) / (double)(fdes * repeats),
               (unsigned long long)fdes, (unsigned long long)frame_atoms, found == fdes ? "" : "  A DIFFERENT COUNT");
    }
    if (table != 0)
    {
        uint64_t times[BUSTER_EXECUTABLE_BENCHMARK_RUNS];
        bool in_order = false;
        for (uint32_t run = 0; run < BUSTER_EXECUTABLE_BENCHMARK_RUNS; run += 1)
        {
            const uint64_t length = arena->length;
            const uint64_t begin = executable_now();
            executable_eh_frame_sort(bytes, fdes, arena, &in_order);
            times[run] = executable_now() - begin;
            arena_pop_to(arena, length);
        }
        printf("  unwind tables, %-16s %8.3f ns per FDE (%s)\n", "sorted check", executable_benchmark_median(times, BUSTER_EXECUTABLE_BENCHMARK_RUNS) / (double)fdes,
               in_order ? "in order" : "out of order");
    }
    arena_pop_to(arena, mark);
}

// The unwind tables' passes over .eh_frame atoms made by hand in the shapes linked objects have, which a generated
// program's (one CIE and its FDEs, no LSDA) don't show: `fdes` FDEs an atom, about 4,096 a row.
typedef enum ExecutableBenchmarkFrameShape
{
    // A CIE and its FDEs, as a C compiler's object has.
    EXECUTABLE_BENCHMARK_FRAMES_PLAIN,
    // A C++ object's at -O2: a CIE and half the FDEs, then a CIE with a personality and the others, each with an LSDA.
    EXECUTABLE_BENCHMARK_FRAMES_HALF_LSDA,
    // A C++ object's at -O0: one FDE in 16 with an LSDA.
    EXECUTABLE_BENCHMARK_FRAMES_FEW_LSDA,
    // A CIE with a personality and its FDEs, each with an LSDA, as libstdc++'s and libgcc's members have.
    EXECUTABLE_BENCHMARK_FRAMES_ALL_LSDA,
    // The same, two FDEs in three with an LSDA's fixup (a null LSDA has none).
    EXECUTABLE_BENCHMARK_FRAMES_SOME_LSDA,
    // Two CIEs, each with half the FDEs, no LSDA: an assembly member's.
    EXECUTABLE_BENCHMARK_FRAMES_TWO_CIES,
    EXECUTABLE_BENCHMARK_FRAMES_SHAPES,
} ExecutableBenchmarkFrameShape;

static const char* const executable_benchmark_frame_shapes[EXECUTABLE_BENCHMARK_FRAMES_SHAPES] = {
    [EXECUTABLE_BENCHMARK_FRAMES_PLAIN] = "a CIE and its FDEs",
    [EXECUTABLE_BENCHMARK_FRAMES_HALF_LSDA] = "two CIEs, half the FDEs with an LSDA",
    [EXECUTABLE_BENCHMARK_FRAMES_FEW_LSDA] = "two CIEs, an FDE in 16 with an LSDA",
    [EXECUTABLE_BENCHMARK_FRAMES_ALL_LSDA] = "a CIE with a personality, every FDE with an LSDA",
    [EXECUTABLE_BENCHMARK_FRAMES_SOME_LSDA] = "a CIE with a personality, two FDEs in three with an LSDA",
    [EXECUTABLE_BENCHMARK_FRAMES_TWO_CIES] = "two CIEs, no LSDA",
};

// Appends a CIE to the atom's bytes at *size: "zR", or with `personality` "zPLR" and its fixup.
static bool executable_benchmark_frame_cie(Link* link, AtomId atom, uint8_t* bytes, uint32_t* size, SymbolId personality)
{
    static const uint8_t plain[24] = { 0x14, 0, 0, 0, 0, 0, 0, 0, 1, 'z', 'R', 0, 1, 0x78, 0x10, 1, 0x1b, 0x0c, 7, 8, 0x90, 1, 0, 0 };
    static const uint8_t handled[32] = { 0x1c, 0, 0, 0, 0, 0, 0, 0, 1, 'z', 'P', 'L', 'R', 0, 1, 0x78, 0x10, 7, 0x9b, 0, 0, 0, 0, 0x1b, 0x1b, 0x0c, 7, 8, 0x90, 1, 0, 0 };
    const uint32_t start = *size;
    const uint32_t length = personality != 0 ? sizeof(handled) : sizeof(plain);
    memcpy(bytes + start, personality != 0 ? handled : plain, length);
    *size = start + length;
    return personality == 0 || link_add_fixup(link, atom, start + 19, BUSTER_LINK_FIXUP_PC32, personality, 0) != 0;
}

// Appends an FDE of the CIE at `cie` for `function`: 24, 32 or 40 bytes by `index`, with an LSDA's field if `handled`
// and its fixup if `lsda`.
static bool executable_benchmark_frame_fde(Link* link, AtomId atom, uint8_t* bytes, uint32_t* size, uint32_t cie, uint32_t index, SymbolId function, bool handled, SymbolId lsda)
{
    const uint32_t start = *size;
    const uint32_t total = 24 + 8 * (index % 3) + (handled ? 8 : 0);
    const uint32_t length = total - 4;
    const uint32_t pointer = start + 4 - cie;
    const uint32_t range = 16 + 16 * (index % 61);
    memset(bytes + start, 0, total);
    memcpy(bytes + start, &length, 4);
    memcpy(bytes + start + 4, &pointer, 4);
    memcpy(bytes + start + 12, &range, 4);
    bytes[start + 16] = handled ? 4 : 0;
    // DW_CFA_advance_loc 1, DW_CFA_def_cfa_offset 16; the rest DW_CFA_nop.
    bytes[start + (handled ? 21 : 17)] = 0x41;
    bytes[start + (handled ? 22 : 18)] = 0x0e;
    bytes[start + (handled ? 23 : 19)] = 0x10;
    *size = start + total;
    return link_add_fixup(link, atom, start + 8, BUSTER_LINK_FIXUP_PC32, function, 0) != 0 && (lsda == 0 || link_add_fixup(link, atom, start + 17, BUSTER_LINK_FIXUP_PC32, lsda, 0) != 0);
}

// One shape's atoms of `fdes` FDEs each: the count, then the count and the entries, as executable_write's passes take the atoms.
static bool executable_benchmark_frames(ExecutableBenchmarkFrameShape shape, uint32_t fdes)
{
    const uint32_t atom_count = fdes < 4096 ? 4096 / fdes : 1;
    const uint32_t total = atom_count * fdes;
    const LinkCapacity capacity = {
        .names = 4,
        .atoms = atom_count + 4,
        .symbols = total + 8,
        .fixups = 2 * total + atom_count + 8,
        .wide_addends = 4,
    };
    Arena tables = arena_reserve(link_capacity_bytes(capacity));
    Arena names = arena_reserve(BUSTER_EXECUTABLE_PAGE_BYTES);
    // An atom's bytes: its CIEs and FDEs of at most 48 bytes.
    const uint64_t atom_bytes = 64 + 48 * (uint64_t)fdes;
    Arena bytes = arena_reserve(atom_count * atom_bytes + BUSTER_EXECUTABLE_PAGE_BYTES);
    Scratch scratch = scratch_begin(0);
    int32_t* table = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, int32_t, 2 * (uint64_t)total + 32);
    // Each atom's FDEs as the count's pass leaves them, with BUSTER_EXECUTABLE_FRAMES_WALKED for one the walk read, and
    // its marks: a byte for each of its fixups, two an FDE at most and a CIE's, and one more.
    const uint64_t atom_marks = 2 * (uint64_t)fdes + 3;
    uint32_t* counts = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint32_t, (uint64_t)atom_count + 1);
    uint8_t* marks = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint8_t, atom_count * atom_marks);
    Link link;
    bool built = tables.base != 0 && names.base != 0 && bytes.base != 0 && table != 0 && counts != 0 && marks != 0 && link_initialize(&link, &tables, &names, capacity);
    const SymbolId personality = built ? link_add_symbol(&link, 0, 0, 0, 0, BUSTER_LINK_SYMBOL_LOCAL | BUSTER_LINK_SYMBOL_FUNCTION, BUSTER_LINK_SOURCE_PROGRAM) : 0;
    const SymbolId lsda = built ? link_add_symbol(&link, 0, 0, 0, 0, BUSTER_LINK_SYMBOL_LOCAL, BUSTER_LINK_SOURCE_PROGRAM) : 0;
    built = built && personality != 0 && lsda != 0;
    const bool two = shape == EXECUTABLE_BENCHMARK_FRAMES_HALF_LSDA || shape == EXECUTABLE_BENCHMARK_FRAMES_FEW_LSDA || shape == EXECUTABLE_BENCHMARK_FRAMES_TWO_CIES;
    const bool personal = shape != EXECUTABLE_BENCHMARK_FRAMES_PLAIN && shape != EXECUTABLE_BENCHMARK_FRAMES_TWO_CIES;
    // The FDEs of an atom's second CIE: the half, or one in 16, at least one where the atom has two FDEs.
    const uint32_t second = !two || fdes < 2                                    ? 0
                            : shape == EXECUTABLE_BENCHMARK_FRAMES_FEW_LSDA ? (fdes + 15) / 16
                                                                            : fdes / 2;
    uint32_t function = 0;
    uint64_t address = 0x400000;
    for (uint32_t a = 0; built && a < atom_count; a += 1)
    {
        uint8_t* atom_base = arena_push(&bytes, atom_bytes, 8);
        const AtomId atom = atom_base != 0 ? link_add_atom(&link, BUSTER_LINK_CLASS_EH_FRAME, 3, atom_bytes, atom_base, 0) : 0;
        built = atom != 0;
        uint32_t size = 0;
        uint32_t cie = 0;
        // A lone CIE has the personality where the shape has one; of two, the second has.
        built = built && executable_benchmark_frame_cie(&link, atom, atom_base, &size, personal && !two ? personality : 0);
        for (uint32_t f = 0; built && f < fdes; f += 1)
        {
            if (two && second != 0 && f == fdes - second)
            {
                cie = size;
                built = executable_benchmark_frame_cie(&link, atom, atom_base, &size, personal ? personality : 0);
            }
            const bool handled = personal && (!two || (second != 0 && f >= fdes - second));
            const bool with = handled && (shape != EXECUTABLE_BENCHMARK_FRAMES_SOME_LSDA || f % 3 != 2);
            const SymbolId target = built ? link_add_symbol(&link, 0, 0, 0, 0, BUSTER_LINK_SYMBOL_LOCAL | BUSTER_LINK_SYMBOL_FUNCTION, BUSTER_LINK_SOURCE_PROGRAM) : 0;
            built = target != 0 && executable_benchmark_frame_fde(&link, atom, atom_base, &size, cie, function, target, handled, with ? lsda : 0);
            if (built)
            {
                link.symbols.reference[target] = 0x100000 + 64 * function;
            }
            function += 1;
        }
        if (built)
        {
            link.atoms.size[atom] = size;
            link.atoms.address[atom] = address;
            address += size;
        }
    }
    static const char* const passes[] = { "count", "entries" };
    for (uint32_t pass = 0; built && pass < BUSTER_ARRAY_LENGTH(passes); pass += 1)
    {
        uint64_t times[BUSTER_EXECUTABLE_BENCHMARK_RUNS];
        uint64_t found = 0;
        bool fit = true;
        for (uint32_t run = 0; run < BUSTER_EXECUTABLE_BENCHMARK_RUNS; run += 1)
        {
            const uint64_t begin = executable_now();
            found = 0;
            // The CIEs found indexable, which a lane keeps over its share of the atoms: each pass starts without any.
            ExecutableCieCache cache = { 0 };
            for (AtomId atom = 1; atom < link.atoms.count; atom += 1)
            {
                bool plain = false;
                const uint32_t count = executable_eh_frame(&link, atom, marks + (atom - 1) * atom_marks, &plain, &cache);
                counts[atom - 1] = (count != UINT32_MAX ? count : 0) | (plain ? 0 : BUSTER_EXECUTABLE_FRAMES_WALKED);
                found += count != UINT32_MAX ? count : 0;
            }
            // The table's pass after the count's, as a link runs them: every atom's entries once every atom is counted.
            uint64_t written = 0;
            for (AtomId atom = 1; pass == 1 && atom < link.atoms.count; atom += 1)
            {
                const uint32_t count = counts[atom - 1] & ~BUSTER_EXECUTABLE_FRAMES_WALKED;
                const bool walked = (counts[atom - 1] & BUSTER_EXECUTABLE_FRAMES_WALKED) != 0;
                fit = executable_eh_frame_entries(&link, atom, count, walked ? marks + (atom - 1) * atom_marks : 0, table + 2 * written, 0x1000, link.atoms.address[atom]) && fit;
                written += count;
            }
            times[run] = executable_now() - begin;
        }
        built = found == total && fit;
        // The entries' pass counts every atom first: its time less the count's is the entries'.
        printf("  unwind shapes, %-56s %5u FDEs an atom, %-7s %8.3f ns per FDE%s\n", executable_benchmark_frame_shapes[shape], fdes, passes[pass],
               executable_benchmark_median(times, BUSTER_EXECUTABLE_BENCHMARK_RUNS) / (double)total, built ? "" : "  A DIFFERENT COUNT");
    }
    scratch_end(scratch);
    arena_release(&tables);
    arena_release(&names);
    arena_release(&bytes);
    return built;
}

// The symbols' references (executable_resolve_symbols) over symbols made by hand, 4,096 a row: blocks of 16 in which
// `others` lanes aren't a plain symbol in an atom, by what those are, in every block or in one of four; one symbol in
// eight has a GOT slot.
typedef enum ExecutableBenchmarkReferenceKind
{
    // In a thread-local atom.
    EXECUTABLE_BENCHMARK_REFERENCE_TLS,
    // Weak and defined nowhere.
    EXECUTABLE_BENCHMARK_REFERENCE_WEAK,
    EXECUTABLE_BENCHMARK_REFERENCE_ABSOLUTE,
    // An IFUNC without a stub, in an executable that takes them.
    EXECUTABLE_BENCHMARK_REFERENCE_IFUNC,
    // One of the linker's own names.
    EXECUTABLE_BENCHMARK_REFERENCE_LINKER,
    // As a static link of hello world has them: of 16, seven weak, five IFUNCs, two thread-local, one of the linker's
    // names and one absolute.
    EXECUTABLE_BENCHMARK_REFERENCE_RUNTIME,
    EXECUTABLE_BENCHMARK_REFERENCE_KINDS,
} ExecutableBenchmarkReferenceKind;

static const char* const executable_benchmark_reference_kinds[EXECUTABLE_BENCHMARK_REFERENCE_KINDS] = {
    [EXECUTABLE_BENCHMARK_REFERENCE_TLS] = "thread-local",
    [EXECUTABLE_BENCHMARK_REFERENCE_WEAK] = "weak, defined nowhere",
    [EXECUTABLE_BENCHMARK_REFERENCE_ABSOLUTE] = "absolute",
    [EXECUTABLE_BENCHMARK_REFERENCE_IFUNC] = "IFUNCs",
    [EXECUTABLE_BENCHMARK_REFERENCE_LINKER] = "the linker's names",
    [EXECUTABLE_BENCHMARK_REFERENCE_RUNTIME] = "a static runtime's mix",
};

#define BUSTER_EXECUTABLE_BENCHMARK_REFERENCE_SYMBOLS 4096
// Passes over the symbols a run, so that a run takes longer than the clock's resolution.
#define BUSTER_EXECUTABLE_BENCHMARK_REFERENCE_PASSES 16

static bool executable_benchmark_references(ExecutableBenchmarkReferenceKind kind, uint32_t others, uint32_t every)
{
    static const uint8_t runtime_mix[16] = {
        EXECUTABLE_BENCHMARK_REFERENCE_WEAK,  EXECUTABLE_BENCHMARK_REFERENCE_IFUNC, EXECUTABLE_BENCHMARK_REFERENCE_WEAK,   EXECUTABLE_BENCHMARK_REFERENCE_TLS,
        EXECUTABLE_BENCHMARK_REFERENCE_IFUNC, EXECUTABLE_BENCHMARK_REFERENCE_WEAK,  EXECUTABLE_BENCHMARK_REFERENCE_LINKER, EXECUTABLE_BENCHMARK_REFERENCE_IFUNC,
        EXECUTABLE_BENCHMARK_REFERENCE_WEAK,  EXECUTABLE_BENCHMARK_REFERENCE_TLS,   EXECUTABLE_BENCHMARK_REFERENCE_IFUNC,  EXECUTABLE_BENCHMARK_REFERENCE_WEAK,
        EXECUTABLE_BENCHMARK_REFERENCE_WEAK,  EXECUTABLE_BENCHMARK_REFERENCE_IFUNC, EXECUTABLE_BENCHMARK_REFERENCE_WEAK,   EXECUTABLE_BENCHMARK_REFERENCE_ABSOLUTE,
    };
    const uint32_t total = BUSTER_EXECUTABLE_BENCHMARK_REFERENCE_SYMBOLS;
    const uint32_t atom_count = 64;
    const LinkCapacity capacity = {
        .names = 8,
        // More than the atoms, so that none is past the class gather's limit.
        .atoms = atom_count + 8,
        .symbols = total + 8,
        .fixups = 4,
        .wide_addends = 4,
    };
    Arena tables = arena_reserve(link_capacity_bytes(capacity));
    Arena names = arena_reserve(BUSTER_EXECUTABLE_PAGE_BYTES);
    Scratch scratch = scratch_begin(0);
    const uint64_t words = (total + 64) / 64 + 1;
    ExecutableShared* shared = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, ExecutableShared, 1);
    ExecutableLayout* layout = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, ExecutableLayout, 1);
    uint64_t* ifunc_bits = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint64_t, words);
    uint64_t* stub_marks = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint64_t, words);
    uint64_t* stub_slot_marks = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint64_t, words);
    uint8_t* got = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint8_t, 8 * ((uint64_t)total + 1));
    Link link;
    bool built = tables.base != 0 && names.base != 0 && shared != 0 && layout != 0 && ifunc_bits != 0 && stub_marks != 0 && stub_slot_marks != 0 && got != 0 &&
                 link_initialize(&link, &tables, &names, capacity);
    if (built)
    {
        memset(shared, 0, sizeof(*shared));
        memset(layout, 0, sizeof(*layout));
        memset(ifunc_bits, 0, words * sizeof(*ifunc_bits));
        memset(stub_marks, 0, words * sizeof(*stub_marks));
        memset(stub_slot_marks, 0, words * sizeof(*stub_slot_marks));
    }
    // Zero-fill atoms: 60 of data and 4 thread-local, 4 KB each, one after another.
    AtomId first_data = 0;
    AtomId first_tls = 0;
    for (uint32_t a = 0; built && a < atom_count; a += 1)
    {
        const bool tls = a >= atom_count - 4;
        const AtomId atom = link_add_atom(&link, tls ? BUSTER_LINK_CLASS_TBSS : BUSTER_LINK_CLASS_BSS, 3, 4096, 0, 0);
        built = atom != 0;
        first_data = a == 0 ? atom : first_data;
        first_tls = a == atom_count - 4 ? atom : first_tls;
        if (built)
        {
            link.atoms.address[atom] = 0x10000 + 4096 * (uint64_t)a;
        }
    }
    const NameId end_name = built ? link_add_name(&link, (const uint8_t*)"_end", 4) : 0;
    built = built && end_name != 0;
    for (uint32_t i = 0; built && i < total; i += 1)
    {
        const uint32_t block = i / 16;
        const uint32_t lane = i % 16;
        // The block's others: `others` lanes spread over the 16, from a lane that moves with the block.
        const uint32_t turned = (lane + 16 - block % 16) % 16;
        const bool mixed = block % every == 0;
        const uint32_t ordinal = turned * others / 16;
        const bool other = mixed && (turned + 1) * others / 16 != ordinal;
        const uint8_t what = kind == EXECUTABLE_BENCHMARK_REFERENCE_RUNTIME ? runtime_mix[(ordinal + block) % 16] : (uint8_t)kind;
        SymbolId symbol = 0;
        if (!other)
        {
            symbol = link_add_symbol(&link, 0, first_data + i % (atom_count - 4), 8 * (uint64_t)(i % 512), 0, BUSTER_LINK_SYMBOL_GLOBAL | BUSTER_LINK_SYMBOL_OBJECT, BUSTER_LINK_SOURCE_PROGRAM);
        }
        else if (what == EXECUTABLE_BENCHMARK_REFERENCE_TLS)
        {
            symbol = link_add_symbol(&link, 0, first_tls + i % 4, 8 * (uint64_t)(i % 512), 0, BUSTER_LINK_SYMBOL_GLOBAL | BUSTER_LINK_SYMBOL_TLS, BUSTER_LINK_SOURCE_PROGRAM);
        }
        else if (what == EXECUTABLE_BENCHMARK_REFERENCE_WEAK)
        {
            symbol = link_add_symbol(&link, 0, 0, 0, 0, BUSTER_LINK_SYMBOL_WEAK | BUSTER_LINK_SYMBOL_FUNCTION, BUSTER_LINK_SOURCE_NONE);
        }
        else if (what == EXECUTABLE_BENCHMARK_REFERENCE_ABSOLUTE)
        {
            symbol = link_add_symbol(&link, 0, 0, 0x400000 + 16 * (uint64_t)i, 0, BUSTER_LINK_SYMBOL_GLOBAL | BUSTER_LINK_SYMBOL_NOTYPE, BUSTER_LINK_SOURCE_ABSOLUTE);
        }
        else if (what == EXECUTABLE_BENCHMARK_REFERENCE_IFUNC)
        {
            symbol = link_add_symbol(&link, 0, first_data + i % (atom_count - 4), 8 * (uint64_t)(i % 512), 0, BUSTER_LINK_SYMBOL_GLOBAL | BUSTER_LINK_SYMBOL_IFUNC, BUSTER_LINK_SOURCE_PROGRAM);
            if (symbol != 0)
            {
                ifunc_bits[symbol / 64] |= 1ull << (symbol % 64);
            }
        }
        else
        {
            symbol = link_add_symbol(&link, end_name, 0, 0, 0, BUSTER_LINK_SYMBOL_GLOBAL | BUSTER_LINK_SYMBOL_NOTYPE, BUSTER_LINK_SOURCE_LINKER);
        }
        built = symbol != 0;
        if (built && i % 8 == 3)
        {
            link.symbols.got_slot[symbol] = symbol;
        }
    }
    if (built)
    {
        shared->got = got;
        shared->scope = BUSTER_EXECUTABLE_SCOPE_STATIC;
        shared->ifuncs = true;
        shared->ifunc_bits = ifunc_bits;
        shared->stub_marks = stub_marks;
        shared->stub_slot_marks = stub_slot_marks;
        shared->words_per_lane = words;
        layout->base = BUSTER_EXECUTABLE_BASE;
        layout->sections[EXECUTABLE_SECTION_TDATA].address = 0x10000 + 4096 * (uint64_t)(atom_count - 4);
        layout->tls_block = 4 * 4096;
        layout->image_size = 0x10000 + 4096 * (uint64_t)atom_count;
        executable_linker_values(layout);
        uint64_t times[BUSTER_EXECUTABLE_BENCHMARK_RUNS];
        ExecutableLaneError error = { 0 };
        uint64_t sum = 0;
        for (uint32_t run = 0; run < BUSTER_EXECUTABLE_BENCHMARK_RUNS; run += 1)
        {
            const uint64_t begin = executable_now();
            for (uint32_t pass = 0; pass < BUSTER_EXECUTABLE_BENCHMARK_REFERENCE_PASSES; pass += 1)
            {
                int64_t bounds[2] = { INT64_MAX, INT64_MIN };
                executable_resolve_symbols(&link, shared, layout, 1, link.symbols.count, bounds, &error);
            }
            times[run] = executable_now() - begin;
        }
        // What the pass wrote, for two builds' rows to agree on: the references' and the slots' sum.
        for (SymbolId symbol = 1; symbol < link.symbols.count; symbol += 1)
        {
            uint64_t slot = 0;
            memcpy(&slot, got + 8 * (uint64_t)symbol, sizeof(slot));
            sum += link.symbols.reference[symbol] + slot;
        }
        built = error.error == EXECUTABLE_ERROR_NONE;
        const uint32_t blocks = total / 16;
        printf("  references, %-24s %2u a block, %-22s %8.3f ns a block (sum %016llx)%s\n", executable_benchmark_reference_kinds[kind], others, every == 1 ? "every block" : "one block in four",
               executable_benchmark_median(times, BUSTER_EXECUTABLE_BENCHMARK_RUNS) / (double)((uint64_t)blocks * BUSTER_EXECUTABLE_BENCHMARK_REFERENCE_PASSES), (unsigned long long)sum,
               built ? "" : "  FAILED");
    }
    scratch_end(scratch);
    arena_release(&tables);
    arena_release(&names);
    return built;
}

// ---------------------------------------------------------------------------------------------------------------------
// Hash

static void executable_benchmark_hash(uint64_t* state)
{
    const uint64_t large = 64ull << 20;
    uint8_t* bytes = executable_benchmark_map(large);
    for (uint64_t i = 0; bytes != 0 && i < large; i += 8)
    {
        const uint64_t random = executable_benchmark_random(state);
        memcpy(bytes + i, &random, sizeof(random));
    }
    static const struct
    {
        const char* name;
        uint64_t size;
        uint64_t piece;
        uint32_t repeats;
    } cases[] = {
        { "256 KB in L2", BUSTER_EXECUTABLE_CHUNK_BYTES, BUSTER_EXECUTABLE_CHUNK_BYTES, 2000 },
        { "256 KB in pieces of 4 KB", BUSTER_EXECUTABLE_CHUNK_BYTES, 4096, 2000 },
        { "256 KB in pieces of 100 bytes", BUSTER_EXECUTABLE_CHUNK_BYTES, 100, 200 },
        { "64 MB", 64ull << 20, 64ull << 20, 4 },
    };
    uint8_t sink = 0;
    for (uint32_t c = 0; bytes != 0 && c < BUSTER_ARRAY_LENGTH(cases); c += 1)
    {
        uint64_t times[BUSTER_EXECUTABLE_BENCHMARK_RUNS];
        for (uint32_t run = 0; run < BUSTER_EXECUTABLE_BENCHMARK_RUNS; run += 1)
        {
            const uint64_t begin = executable_now();
            for (uint32_t repeat = 0; repeat < cases[c].repeats; repeat += 1)
            {
                ExecutableHash hash;
                uint8_t output[BUSTER_EXECUTABLE_BUILD_ID_BYTES];
                executable_hash_begin(&hash);
                for (uint64_t at = 0; at < cases[c].size; at += cases[c].piece)
                {
                    executable_hash_bytes(&hash, bytes + at, cases[c].piece < cases[c].size - at ? cases[c].piece : cases[c].size - at);
                }
                executable_hash_end(&hash, output);
                sink ^= output[0];
            }
            times[run] = executable_now() - begin;
        }
        const double nanoseconds = executable_benchmark_median(times, BUSTER_EXECUTABLE_BENCHMARK_RUNS) / cases[c].repeats;
        printf("  %-30s %10.1f ns, %6.1f GB/s\n", cases[c].name, nanoseconds, (double)cases[c].size / nanoseconds);
    }
    printf("  (%02x)\n", sink);
    if (bytes != 0)
    {
        munmap(bytes, large);
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Links

typedef struct ExecutableBenchmarkWrite ExecutableBenchmarkWrite;
struct ExecutableBenchmarkWrite
{
    Link* link;
    ExecutableOptions options;
    // The path again, with its NUL, for unlink.
    const char* path;
    // How many writes to time after a warm-up, and whether each goes over the last one's file or makes a new one.
    uint32_t runs;
    bool in_place;
    // With `restore`, lane 0 copies saved_bytes from `saved` to it before each write, outside the time: binding's bytes
    // of the atoms a dynamic PIE's TLS relaxation rewrites.
    uint8_t* restore;
    const uint8_t* saved;
    uint64_t saved_bytes;
    // Before each timed write, classify this lane's fixup kinds with a scalar scan for this many nanoseconds.
    uint64_t after_scalar;
    ExecutableResult result;
    uint64_t totals[BUSTER_EXECUTABLE_BENCHMARK_MAX_RUNS];
    uint64_t phases[EXECUTABLE_PHASES][BUSTER_EXECUTABLE_BENCHMARK_MAX_RUNS];
    bool succeeded;
};

// The scalar twin of fixup-kind classification is representative lighter work before the complete writer. Keep
// every lane busy over its own bounded input slice; the scan is outside the timed interval and doesn't change it.
__attribute__((noinline)) static void executable_benchmark_after_scalar(const Link* link, uint64_t nanoseconds)
{
    const uint64_t count = link->fixups.count - 1;
    const FixupId begin = 1 + (FixupId)(count * lane_index() / lane_count());
    const FixupId end = 1 + (FixupId)(count * (lane_index() + 1) / lane_count());
    const uint64_t until = executable_now() + nanoseconds;
    while (executable_now() < until)
    {
        uint64_t found = 0;
        #pragma clang loop vectorize(disable) interleave(disable)
        for (FixupId i = begin; i < end; i += 1)
        {
            const uint8_t kind = link->fixups.kind[i];
            found += kind == BUSTER_LINK_FIXUP_TLSGD || kind == BUSTER_LINK_FIXUP_TLSLD;
        }
        __asm__ volatile("" : : "r"(found) : "memory");
    }
}

// The lanes' entry point: the warm-up and the timed writes, all in one group, as a compiler runs its phases. Lane 0
// removes the output before a new file's write, outside the time, and times each write from its start to its return.
static void executable_benchmark_lane_main(void* argument)
{
    ExecutableBenchmarkWrite* write = argument;
    const bool first = lane_index() == 0;
    bool succeeded = true;
    for (uint32_t run = 0; succeeded && run <= write->runs; run += 1)
    {
        if (first && !write->in_place)
        {
            unlink(write->path);
        }
        if (first && write->restore != 0)
        {
            memcpy(write->restore, write->saved, write->saved_bytes);
        }
        if (run > 0 && write->after_scalar != 0)
        {
            executable_benchmark_after_scalar(write->link, write->after_scalar);
        }
        lane_sync();
        const uint64_t begin = executable_now();
        succeeded = executable_write(write->link, &write->options, &write->result);
        const uint64_t end = executable_now();
        // Run 0 is the warm-up.
        if (first && run > 0)
        {
            write->totals[run - 1] = end - begin;
            uint64_t previous = write->result.start_time;
            for (uint32_t phase = 0; phase < EXECUTABLE_PHASES; phase += 1)
            {
                write->phases[phase][run - 1] = write->result.phase_times[phase] - previous;
                previous = write->result.phase_times[phase];
            }
        }
    }
    if (first)
    {
        write->succeeded = succeeded;
    }
}

// Runs the writes on the command's group of `lanes` lanes. Returns whether they all succeeded.
static bool executable_benchmark_write(ExecutableBenchmarkWrite* write, uint32_t lanes, uint32_t runs, bool in_place)
{
    write->runs = runs;
    write->in_place = in_place;
    write->succeeded = false;
    return lane_run(lanes, executable_benchmark_lane_main, write, 0) && write->succeeded;
}

// The floor: `size` bytes from memory written as executable_write writes them, in place (over a file of that size) or
// to a new file (removed first, outside the time), opened and closed: one pwrite, in nanoseconds.
static uint64_t executable_benchmark_floor(const char* path, const uint8_t* bytes, uint64_t size, bool in_place)
{
    if (!in_place)
    {
        unlink(path);
    }
    const uint64_t begin = executable_now();
    const int file = in_place ? open(path, O_RDWR | O_CLOEXEC) : open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0777);
    const struct iovec piece = {
        .iov_base = (void*)bytes,
        .iov_len = size,
    };
    const int error = file >= 0 ? executable_write_all(file, &piece, 1, 0, false) : errno;
    if (file >= 0)
    {
        close(file);
    }
    const uint64_t result = executable_now() - begin;
    if (error != 0)
    {
        fprintf(stderr, "the floor's write failed: %s\n", strerror(error));
    }
    return result;
}

static const char* const executable_benchmark_phase_names[EXECUTABLE_PHASES] = {
    "count",
    "layout",
    "symbols",
    "dynamic",
    "open",
    "chunks",
    "finish",
};

// The soname of the benchmark's shared libraries.
#define BUSTER_EXECUTABLE_BENCHMARK_SONAME "libbuster-benchmark.so"

// Extra original ABI probes for --tls: one function and one distinct TLS symbol per worker. Their names are
// present before bind_begin, their bytes before bind_end. Each probe returns its TLS value through a real
// __tls_get_addr call. Half of GD's definitions are preemptible; LD's are hidden module-relative definitions. The
// imported probes (a dynamic PIE's alone) reach libc.so.6's errno instead, its symbol after the others (first + 1 + 2 *
// count); the values are defined all the same. The control's probes (a dynamic PIE's alone) have the general-dynamic
// probes' bytes, atoms and fixups without TLS: a PC32 to a data object and a call of the first probe, which no write
// rewrites, so that the general-dynamic rows less the control's are what the relaxation costs.
static SymbolId executable_benchmark_tls_symbols(LinkProgram* program, uint32_t count, bool local, bool imported, bool control)
{
    Link* link = &program->link;
    const SymbolId first = link_program_symbol(link, "__tls_get_addr", 0, false, BUSTER_LINK_SYMBOL_GLOBAL | BUSTER_LINK_SYMBOL_FUNCTION, BUSTER_LINK_SOURCE_RUNTIME_SHARED);
    for (uint32_t i = 0; first != 0 && i < count; i += 1)
    {
        link_program_symbol(link, "buster_tls_probe_", i, true, BUSTER_LINK_SYMBOL_GLOBAL | BUSTER_LINK_SYMBOL_FUNCTION, BUSTER_LINK_SOURCE_PROGRAM);
        const uint8_t hidden = local || i % 2 == 0 ? BUSTER_LINK_SYMBOL_HIDDEN : 0;
        const uint8_t type = control ? BUSTER_LINK_SYMBOL_OBJECT : BUSTER_LINK_SYMBOL_TLS;
        link_program_symbol(link, "buster_tls_value_", i, true, BUSTER_LINK_SYMBOL_GLOBAL | type | hidden, BUSTER_LINK_SOURCE_PROGRAM);
    }
    if (first != 0 && imported)
    {
        link_program_symbol(link, "errno", 0, false, BUSTER_LINK_SYMBOL_GLOBAL | BUSTER_LINK_SYMBOL_TLS, BUSTER_LINK_SOURCE_RUNTIME_SHARED);
    }
    return link->error == LINK_ERROR_NONE ? first : 0;
}

static bool executable_benchmark_tls_atoms(LinkProgram* program, SymbolId first, uint32_t count, bool local, bool imported, bool control)
{
    // sub rsp,8; TLSGD lea and prefixed PLT call, or TLSLD lea/call and DTPOFF32 lea; load; add rsp,8; ret.
    static const uint8_t gd[] = {
        0x48,
        0x83,
        0xec,
        8,
        0x66,
        0x48,
        0x8d,
        0x3d,
        0,
        0,
        0,
        0,
        0x66,
        0x66,
        0x48,
        0xe8,
        0,
        0,
        0,
        0,
        0x48,
        0x8b,
        0,
        0x48,
        0x83,
        0xc4,
        8,
        0xc3,
    };
    static const uint8_t ld[] = {
        0x48,
        0x83,
        0xec,
        8,
        0x48,
        0x8d,
        0x3d,
        0,
        0,
        0,
        0,
        0xe8,
        0,
        0,
        0,
        0,
        0x48,
        0x8d,
        0x80,
        0,
        0,
        0,
        0,
        0x48,
        0x8b,
        0,
        0x48,
        0x83,
        0xc4,
        8,
        0xc3,
    };
    const uint64_t size = local ? sizeof(ld) : sizeof(gd);
    Link* link = &program->link;
    // The original workload uses initial-exec too, requiring the whole module to fit dlopen's static TLS reserve.
    // Keep 64 backing objects and cycle the distinct symbols over them: GD still allocates one pair per symbol,
    // and every probe's ABI result is checked without requiring a non-default loader tunable for large workloads.
    AtomId data_atoms[BUSTER_EXECUTABLE_BENCHMARK_TLS_OBJECTS] = { 0 };
    bool result = first != 0;
    for (uint32_t i = 0; result && i < count; i += 1)
    {
        const SymbolId function = first + 1 + 2 * i;
        const SymbolId value_symbol = function + 1;
        const SymbolId target = imported ? first + 1 + 2 * count : value_symbol;
        uint8_t* code = BUSTER_ARENA_PUSH_ARRAY(&program->bytes, uint8_t, size);
        uint64_t* value = i < BUSTER_ARRAY_LENGTH(data_atoms) ? BUSTER_ARENA_PUSH_ARRAY(&program->bytes, uint64_t, 1) : 0;
        result = code != 0 && (i >= BUSTER_ARRAY_LENGTH(data_atoms) || value != 0);
        if (result)
        {
            memcpy(code, local ? ld : gd, size);
            if (value != 0)
            {
                *value = (uint64_t)i + 1;
            }
            const AtomId text = link_add_atom(link, BUSTER_LINK_CLASS_TEXT, 4, size, code, i % program->options.units);
            result = text != 0 && link_define_symbol(link, function, text, 0, size) &&
                     link_add_fixup(link, text, local ? 7 : 8, control ? BUSTER_LINK_FIXUP_PC32 : local ? BUSTER_LINK_FIXUP_TLSLD : BUSTER_LINK_FIXUP_TLSGD, target, -4) != 0 &&
                     link_add_fixup(link, text, local ? 12 : 16, BUSTER_LINK_FIXUP_CALL, control ? first + 1 : first, -4) != 0;
            result = result && (!local || link_add_fixup(link, text, 19, BUSTER_LINK_FIXUP_DTPOFF32, target, 0) != 0);
            if (result && value != 0)
            {
                data_atoms[i] = link_add_atom(link, control ? BUSTER_LINK_CLASS_DATA : BUSTER_LINK_CLASS_TDATA, 3, 8, (uint8_t*)value, i % program->options.units);
            }
            const AtomId data = data_atoms[i % BUSTER_ARRAY_LENGTH(data_atoms)];
            result = result && data != 0 && link_define_symbol(link, value_symbol, data, 0, 8);
            program->code_bytes += size;
        }
    }
    return result;
}

static bool executable_benchmark_tls_runs(const char* path, uint32_t count)
{
    void* library = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    bool result = library != 0;
    for (uint32_t i = 0; result && i < count; i += 1)
    {
        char name[64];
        snprintf(name, sizeof(name), "buster_tls_probe_%u", i);
        uint64_t (*probe)(void) = (uint64_t (*)(void))dlsym(library, name);
        result = probe != 0 && probe() == (uint64_t)(i % BUSTER_EXECUTABLE_BENCHMARK_TLS_OBJECTS) + 1;
    }
    if (library != 0)
    {
        dlclose(library);
    }
    return result;
}

// Whether the dynamic PIE `file` (`size` bytes, at base 0) has an R_X86_64_TPOFF64 relocation in .rela.dyn at `place`
// against the dynamic symbol `name`: the slot an initial-exec access to `name` reads.
static bool executable_benchmark_tpoff_slot(const uint8_t* file, uint64_t size, uint64_t place, const char* name)
{
    Elf64_Ehdr header;
    bool result = size >= sizeof(header);
    if (result)
    {
        memcpy(&header, file, sizeof(header));
        result = header.e_shoff <= size && header.e_shentsize == sizeof(Elf64_Shdr) && header.e_shstrndx < header.e_shnum &&
                 (uint64_t)header.e_shnum * sizeof(Elf64_Shdr) <= size - header.e_shoff;
    }
    const Elf64_Shdr* sections = result ? (const Elf64_Shdr*)(file + header.e_shoff) : 0;
    const Elf64_Shdr* names = result ? &sections[header.e_shstrndx] : 0;
    bool found = false;
    for (uint32_t i = 0; result && !found && i < header.e_shnum; i += 1)
    {
        const Elf64_Shdr* rela = &sections[i];
        const bool named = rela->sh_type == SHT_RELA && names->sh_offset + rela->sh_name + sizeof(".rela.dyn") <= size &&
                           memcmp(file + names->sh_offset + rela->sh_name, ".rela.dyn", sizeof(".rela.dyn")) == 0;
        const Elf64_Shdr* symbols = named && rela->sh_link < header.e_shnum ? &sections[rela->sh_link] : 0;
        const Elf64_Shdr* strings = symbols != 0 && symbols->sh_link < header.e_shnum ? &sections[symbols->sh_link] : 0;
        const bool readable = strings != 0 && rela->sh_offset + rela->sh_size <= size && symbols->sh_offset + symbols->sh_size <= size &&
                              strings->sh_offset + strings->sh_size <= size;
        for (uint64_t at = 0; readable && !found && at + sizeof(Elf64_Rela) <= rela->sh_size; at += sizeof(Elf64_Rela))
        {
            Elf64_Rela entry;
            memcpy(&entry, file + rela->sh_offset + at, sizeof(entry));
            const uint64_t symbol = ELF64_R_SYM(entry.r_info);
            Elf64_Sym record = { 0 };
            const bool listed = (symbol + 1) * sizeof(Elf64_Sym) <= symbols->sh_size;
            if (listed)
            {
                memcpy(&record, file + symbols->sh_offset + symbol * sizeof(Elf64_Sym), sizeof(record));
            }
            const uint64_t length = strlen(name) + 1;
            found = entry.r_offset == place && ELF64_R_TYPE(entry.r_info) == R_X86_64_TPOFF64 && listed && record.st_name + length <= strings->sh_size &&
                    memcmp(file + strings->sh_offset + record.st_name, name, length) == 0;
        }
    }
    return found;
}

// A dynamic PIE's probes as the last write relaxed them in the link's bytes (#515), each against its own target: each
// general-dynamic one to local-exec and each local-dynamic one to its mov %fs:0, the offset (the lea's, or the
// DTPOFF32's) its thread-local's own offset from the thread pointer (the symbol's reference after layout); each
// imported one to initial-exec, its field reaching a slot of `file` that an R_X86_64_TPOFF64 against errno fills; and
// each control probe as it was, its lea's and call's opcodes in place. The probes are link-only code: nothing calls
// them (the control's call is to the first probe, chosen for its fixup's kind alone, and would recurse if run).
static bool executable_benchmark_tls_relaxed(const Link* link, const uint8_t* file, uint64_t size, SymbolId first, uint32_t count, bool local, bool imported,
                                             bool control)
{
    static const uint8_t lea[4] = { 0x66, 0x48, 0x8d, 0x3d };
    static const uint8_t call[4] = { 0x66, 0x66, 0x48, 0xe8 };
    static const uint8_t gd_le[12] = { 0x64, 0x48, 0x8b, 0x04, 0x25, 0x00, 0x00, 0x00, 0x00, 0x48, 0x8d, 0x80 };
    static const uint8_t gd_ie[12] = { 0x64, 0x48, 0x8b, 0x04, 0x25, 0x00, 0x00, 0x00, 0x00, 0x48, 0x03, 0x05 };
    static const uint8_t ld_le[12] = { 0x66, 0x66, 0x66, 0x64, 0x48, 0x8b, 0x04, 0x25, 0x00, 0x00, 0x00, 0x00 };
    const uint8_t* expected = local ? ld_le : imported ? gd_ie : gd_le;
    bool result = true;
    uint64_t slot = 0;
    for (uint32_t i = 0; result && i < count; i += 1)
    {
        const SymbolId function = first + 1 + 2 * i;
        const AtomId atom = link->symbols.atom[function];
        const uint8_t* code = link->atoms.bytes[atom];
        int32_t field = 0;
        memcpy(&field, code + (local ? 19 : 16), sizeof(field));
        // An initial-exec field's slot: from the end of the add, at byte 20.
        const uint64_t reached = link->atoms.address[atom] + 20 + (uint64_t)(int64_t)field;
        const bool kept = memcmp(code + 4, lea, sizeof(lea)) == 0 && memcmp(code + 12, call, sizeof(call)) == 0;
        const bool relaxed = memcmp(code + 4, expected, sizeof(gd_le)) == 0;
        // The first probe's slot is checked against the file; the others must reach the same one.
        const bool target = imported ? (i == 0 ? executable_benchmark_tpoff_slot(file, size, reached, "errno") : reached == slot)
                                     : field == (int32_t)link->symbols.reference[function + 1];
        result = control ? kept : relaxed && target;
        slot = i == 0 ? reached : slot;
    }
    return result;
}

// With `runtime`, the program calls libc: it is bound against the runtime (bind.c) and written as the runtime's kind
// is for, a dynamic PIE, a static executable (runtime_import_static's), a static PIE (runtime_import_static_pie's) or a
// shared library (runtime_import_shared's, the program generated as one), its inputs from dynamic.c; otherwise it is
// written as a static executable without libc. A shared library replaces an existing file by rename, rather than
// rewriting its inode. With `tls`, a dynamic PIE or a shared library also has a probe per worker
// (executable_benchmark_tls_symbols): a shared library keeps their accesses, and a dynamic PIE relaxes them, which
// rewrites the probes' bytes so that a write over them again would refuse them, so each write of one starts from
// binding's bytes, put back outside the time (ExecutableBenchmarkWrite.restore).
static bool executable_benchmark_link(const char* directory, uint32_t functions, uint32_t lanes, uint64_t seed, const Runtime* runtime, const char* tls, uint64_t after_scalar)
{
    const bool static_runtime = runtime != 0 && runtime_kind_is_static(runtime->kind);
    const bool pie = runtime != 0 && runtime->kind == RUNTIME_KIND_STATIC_PIE;
    const bool library = runtime != 0 && runtime->kind == RUNTIME_KIND_SHARED;
    const String8 soname = {
        .pointer = BUSTER_EXECUTABLE_BENCHMARK_SONAME,
        .length = sizeof(BUSTER_EXECUTABLE_BENCHMARK_SONAME) - 1,
    };
    LinkProgramOptions options = link_program_default_options();
    options.seed = seed;
    options.functions = functions;
    options.units = functions / 200 > 4 ? functions / 200 : 4;
    options.globals = functions / 50 > 32 ? functions / 50 : 32;
    options.libc = runtime != 0;
    options.absolute = runtime == 0;
    options.shared = library;
    LinkProgram program;
    char path[BUSTER_EXECUTABLE_BENCHMARK_PATH_BYTES];
    snprintf(path, sizeof(path), "%s/buster-executable-benchmark-%d", directory, (int)getpid());
    Arena bind_arena = { 0 };
    Bind bind = { 0 };
    ExecutableDynamic dynamic = { 0 };
    ExecutableRuntime static_inputs = { 0 };
    const bool local = tls != 0 && strcmp(tls, "local") == 0;
    const bool imported = tls != 0 && strcmp(tls, "imported") == 0;
    const bool control = tls != 0 && strcmp(tls, "control") == 0;
    // A dynamic PIE relaxes the probes' accesses: binding's bytes from the probes' (tls_bytes into program.bytes) on,
    // kept in `saved` and put back before each write (the control's too, which no write changes, so that its runs pay
    // the same copy outside the time).
    const bool relaxes = tls != 0 && runtime != 0 && runtime->kind == RUNTIME_KIND_DYNAMIC;
    SymbolId tls_first = 0;
    uint64_t tls_bytes = 0;
    uint8_t* saved = 0;
    uint64_t saved_bytes = 0;
    bool result = false;
    if (runtime != 0)
    {
        uint64_t name_bytes = 0;
        uint64_t atom_bytes = 0;
        LinkCapacity extra = bind_capacity(runtime, &name_bytes, &atom_bytes);
        if (tls != 0)
        {
            extra.names += 2 * functions + 2;
            extra.symbols += 2 * functions + 2;
            extra.atoms += 2 * functions;
            extra.fixups += 3 * functions;
            name_bytes += 64 * (uint64_t)functions + 32;
            atom_bytes += 48 * (uint64_t)functions;
        }
        bind_arena = arena_reserve(BUSTER_EXECUTABLE_BENCHMARK_BIND_BYTES);
        result = link_program_generate_begin(&program, options, extra, name_bytes, atom_bytes) && bind_arena.base != 0;
        tls_first = result && tls != 0 ? executable_benchmark_tls_symbols(&program, functions, local, imported, control) : 0;
        result = result && (tls == 0 || tls_first != 0);
        result = result && bind_begin(&bind, &program.link, runtime, &program.bytes, options.units, &bind_arena);
        result = result && link_program_generate_atoms(&program);
        tls_bytes = program.bytes.length;
        result = result && (tls == 0 || executable_benchmark_tls_atoms(&program, tls_first, functions, local, imported, control));
        result = result && bind_end(&bind, &program.link);
        result = result && link_program_generate_end(&program);
        result = result && link_check(&program.link) == LINK_ERROR_NONE &&
                 (static_runtime || (library ? dynamic_shared_inputs(&dynamic, runtime, &bind, soname, &bind_arena) : dynamic_inputs(&dynamic, runtime, &bind, &bind_arena)));
        if (result && relaxes)
        {
            saved_bytes = program.bytes.length - tls_bytes;
            saved = executable_benchmark_map(saved_bytes);
            result = saved != 0;
            if (result)
            {
                memcpy(saved, program.bytes.base + tls_bytes, saved_bytes);
            }
        }
        if (result && pie)
        {
            dynamic_static_pie_inputs(&dynamic, &static_inputs, runtime, &bind);
        }
        else if (result && static_runtime)
        {
            dynamic_static_inputs(&static_inputs, runtime, &bind);
        }
    }
    else
    {
        result = link_program_generate(&program, options);
    }
    ExecutableBenchmarkWrite write = {
        .link = &program.link,
        .options = {
            .path = {
                .pointer = path,
                .length = strlen(path),
            },
            .entry = library ? 0 : runtime != 0 ? dynamic_global(runtime, &bind, "_start") : program.entry,
            .dynamic = runtime != 0 && (!static_runtime || pie) ? &dynamic : 0,
            .runtime = static_runtime ? &static_inputs : 0,
        },
        .path = path,
        .restore = saved != 0 ? program.bytes.base + tls_bytes : 0,
        .saved = saved,
        .saved_bytes = saved_bytes,
        .after_scalar = after_scalar * 1000000ull,
    };
    // A first write, which also fills the layout columns for the kernel's run on the program.
    result = result && executable_benchmark_write(&write, lanes, 0, false);
    const uint64_t size = write.result.file_size;
    const uint32_t runs = size > BUSTER_EXECUTABLE_BENCHMARK_LARGE_BYTES ? BUSTER_EXECUTABLE_BENCHMARK_LARGE_RUNS : BUSTER_EXECUTABLE_BENCHMARK_LINK_RUNS;
    if (result && pie)
    {
        printf("%u workers, bound against the static PIE's runtime and written as a static PIE: %u atoms, %u fixups, %llu bytes of code, %llu stubs, %llu "
               "relocations (%llu RELATIVE), %llu GOT slots, a %llu-byte file in %llu chunks, %u lane%s:\n",
               functions, program.link.atoms.count - 1, program.link.fixups.count - 1, (unsigned long long)program.code_bytes, (unsigned long long)write.result.stubs,
               (unsigned long long)write.result.relocations, (unsigned long long)write.result.relative_relocations, (unsigned long long)write.result.got_slots,
               (unsigned long long)size, (unsigned long long)write.result.chunks, lanes, lanes == 1 ? "" : "s");
    }
    else if (result && static_runtime)
    {
        printf("%u workers, bound against the static runtime and written as a static executable: %u atoms, %u fixups, %llu bytes of code, %llu stubs, %llu IRELATIVE "
               "relocations, %llu GOT slots, a %llu-byte file in %llu chunks, %u lane%s:\n",
               functions, program.link.atoms.count - 1, program.link.fixups.count - 1, (unsigned long long)program.code_bytes, (unsigned long long)write.result.stubs,
               (unsigned long long)write.result.relocations, (unsigned long long)write.result.got_slots, (unsigned long long)size, (unsigned long long)write.result.chunks,
               lanes, lanes == 1 ? "" : "s");
    }
    else if (result && library)
    {
        printf("%u workers, bound against the shared library's runtime and written as a shared library: %u atoms, %u fixups, %llu bytes of code, %llu dynamic "
               "symbols, %llu relocations in .rela.dyn (%llu relative) and %llu in %llu words of .relr.dyn, %llu stubs, a %llu-byte file in %llu chunks, %u lane%s:\n",
               functions, program.link.atoms.count - 1, program.link.fixups.count - 1, (unsigned long long)program.code_bytes, (unsigned long long)write.result.dynamic_symbols,
               (unsigned long long)write.result.relocations, (unsigned long long)write.result.relative_relocations, (unsigned long long)write.result.relr_relocations,
               (unsigned long long)write.result.relr_words, (unsigned long long)write.result.stubs, (unsigned long long)size, (unsigned long long)write.result.chunks, lanes,
               lanes == 1 ? "" : "s");
    }
    else if (result && runtime != 0)
    {
        printf("%u workers%s, bound and written as a dynamic PIE: %u atoms, %u fixups, %llu bytes of code, %llu dynamic symbols, %llu relocations in .rela.dyn (%llu "
               "relative) and %llu in %llu words of .relr.dyn, %llu stubs, a %llu-byte file in %llu chunks, %u lane%s:\n",
               functions,
               control ? " with a control probe each (the general-dynamic one's bytes without TLS)"
               : imported ? " with an imported general-dynamic TLS probe each"
               : local    ? " with a local-dynamic TLS probe each"
               : tls != 0 ? " with a general-dynamic TLS probe each"
                          : "",
               program.link.atoms.count - 1, program.link.fixups.count - 1, (unsigned long long)program.code_bytes, (unsigned long long)write.result.dynamic_symbols,
               (unsigned long long)write.result.relocations, (unsigned long long)write.result.relative_relocations, (unsigned long long)write.result.relr_relocations,
               (unsigned long long)write.result.relr_words, (unsigned long long)write.result.stubs, (unsigned long long)size, (unsigned long long)write.result.chunks, lanes,
               lanes == 1 ? "" : "s");
    }
    else if (result)
    {
        printf("%u workers: %u atoms, %u fixups, %llu bytes of code, a %llu-byte file in %llu chunks, %u lane%s:\n", functions, program.link.atoms.count - 1,
               program.link.fixups.count - 1, (unsigned long long)program.code_bytes, (unsigned long long)size, (unsigned long long)write.result.chunks, lanes,
               lanes == 1 ? "" : "s");
    }
    else
    {
        printf("%u workers: %s (error %d)\n", functions, program.problem != 0 ? program.problem : "executable_write failed", write.result.error);
    }
    for (uint32_t place = 0; result && place < 2; place += 1)
    {
        const bool in_place = place == 0;
        result = executable_benchmark_write(&write, lanes, runs, in_place);
        const ExecutableWrite expected = in_place ? (library ? EXECUTABLE_WRITE_RENAMED : EXECUTABLE_WRITE_IN_PLACE) : EXECUTABLE_WRITE_CREATED;
        result = result && write.result.write == expected;
        if (result)
        {
            const double total = executable_benchmark_median(write.totals, runs);
            printf("  %-9s %10.1f us (%5.2f GB/s):", in_place ? (library ? "replace" : "in place") : "new file", total / 1000.0, (double)size / total);
            for (uint32_t phase = 0; phase < EXECUTABLE_PHASES; phase += 1)
            {
                printf(" %s %.1f", executable_benchmark_phase_names[phase], executable_benchmark_median(write.phases[phase], runs) / 1000.0);
            }
            printf("\n");
        }
    }
    if (result && tls != 0 && !relaxes)
    {
        result = executable_benchmark_tls_runs(path, functions);
        const uint32_t objects = functions < BUSTER_EXECUTABLE_BENCHMARK_TLS_OBJECTS ? functions : BUSTER_EXECUTABLE_BENCHMARK_TLS_OBJECTS;
        printf("  %s-dynamic TLS: %u callable probes and distinct symbols, %u backing objects, %s\n", tls, functions, objects,
               result ? "all results checked" : "failed");
    }
    // The floor, from the file just written.
    uint8_t* bytes = result ? executable_benchmark_map(size + 1) : 0;
    const int file = bytes != 0 ? open(path, O_RDONLY | O_CLOEXEC) : -1;
    result = result && file >= 0 && pread(file, bytes, size, 0) == (ssize_t)size;
    if (file >= 0)
    {
        close(file);
    }
    if (result && relaxes)
    {
        result = executable_benchmark_tls_relaxed(&program.link, bytes, size, tls_first, functions, local, imported, control);
        printf("  %s: %u %s, %s\n", tls, functions,
               control ? "probes without TLS, none rewritten" : imported ? "accesses relaxed to initial-exec through errno's GOT slot" : "accesses relaxed to local-exec",
               result ? "every probe checked against its target" : "failed");
    }
    for (uint32_t place = 0; result && place < 2; place += 1)
    {
        uint64_t floors[BUSTER_EXECUTABLE_BENCHMARK_MAX_RUNS];
        executable_benchmark_floor(path, bytes, size, place == 0);
        for (uint32_t run = 0; run < runs; run += 1)
        {
            floors[run] = executable_benchmark_floor(path, bytes, size, place == 0);
        }
        const double floor = executable_benchmark_median(floors, runs);
        printf("  %-9s %10.1f us (%5.2f GB/s): the floor, one pwrite\n", place == 0 ? "in place" : "new file", floor / 1000.0, (double)size / floor);
    }
    if (result && lanes == 1 && runtime == 0)
    {
        executable_benchmark_program_kernel(&program.link, 0);
        Scratch scratch = scratch_begin(0);
        executable_benchmark_unwind(&program.link, scratch.arena);
        scratch_end(scratch);
    }
    if (bytes != 0)
    {
        munmap(bytes, size + 1);
    }
    if (saved != 0)
    {
        munmap(saved, saved_bytes);
    }
    unlink(path);
    link_program_release(&program);
    arena_release(&bind_arena);
    return result;
}

// ---------------------------------------------------------------------------------------------------------------------
// The command

static bool executable_benchmark_parse_u64(const char* text, uint64_t* value)
{
    char* end = 0;
    const unsigned long long parsed = strtoull(text, &end, 0);
    const bool result = end != text && *end == 0;
    *value = result ? parsed : *value;
    return result;
}

// A slice of the ramp: BUSTER_EXECUTABLE_BENCHMARK_RAMP_MULTIPLIES multiplies, each waiting for the one before.
static uint64_t executable_benchmark_ramp_slice(uint64_t x)
{
    for (uint32_t i = 0; i < BUSTER_EXECUTABLE_BENCHMARK_RAMP_MULTIPLIES; i += 1)
    {
        x = x * 0x9E3779B97F4A7C15ull + 1;
        __asm__ volatile("" : "+r"(x));
    }
    return x;
}

// Keeps the core busy for BUSTER_EXECUTABLE_BENCHMARK_RAMP_NS, so that the first row runs at the clock the later ones
// do, and says how long a slice took at first and at the end: their ratio is the clock's step.
static void executable_benchmark_ramp(void)
{
    const uint64_t begin = executable_now();
    uint64_t now = begin;
    uint64_t first = 0;
    uint64_t last = 0;
    uint64_t x = 1;
    while (now - begin < BUSTER_EXECUTABLE_BENCHMARK_RAMP_NS)
    {
        const uint64_t start = now;
        x = executable_benchmark_ramp_slice(x);
        now = executable_now();
        last = now - start;
        first = first == 0 ? last : first;
    }
    printf("Before the rows, the core ran for %.1f ms: %u dependent multiplies took %.1f us at first and %.1f us at the end.\n", (double)(now - begin) / 1e6,
           BUSTER_EXECUTABLE_BENCHMARK_RAMP_MULTIPLIES, (double)first / 1e3, (double)last / 1e3);
}

int run_executable_benchmark(int argc, char** argv);

int run_executable_benchmark(int argc, char** argv)
{
    const char* directory = oracle_temporary_directory();
    uint32_t functions[BUSTER_EXECUTABLE_BENCHMARK_MAX_PROGRAMS];
    uint32_t program_count = BUSTER_ARRAY_LENGTH(executable_benchmark_functions);
    memcpy(functions, executable_benchmark_functions, sizeof(executable_benchmark_functions));
    uint64_t lanes = 1;
    uint64_t seed = 1;
    uint64_t after_scalar = 0;
    const char* only = 0;
    const char* tls = 0;
    bool valid = true;
    for (int i = 1; i < argc; i += 1)
    {
        if (strcmp(argv[i], "--directory") == 0 && i + 1 < argc)
        {
            directory = argv[i + 1];
            i += 1;
        }
        else if (strcmp(argv[i], "--functions") == 0 && i + 1 < argc)
        {
            // A list separated by commas.
            program_count = 0;
            const char* text = argv[i + 1];
            while (valid && *text != 0 && program_count < BUSTER_EXECUTABLE_BENCHMARK_MAX_PROGRAMS)
            {
                char* end = 0;
                const unsigned long long parsed = strtoull(text, &end, 0);
                valid = end != text && parsed >= 1 && parsed <= BUSTER_LINK_PROGRAM_MAX_COUNT && (*end == 0 || *end == ',');
                functions[program_count] = (uint32_t)parsed;
                program_count += valid ? 1 : 0;
                text = *end == ',' ? end + 1 : end;
            }
            valid = valid && program_count != 0;
            i += 1;
        }
        else if (strcmp(argv[i], "--lanes") == 0 && i + 1 < argc)
        {
            valid = valid && executable_benchmark_parse_u64(argv[i + 1], &lanes) && lanes >= 1 && lanes <= BUSTER_LANE_MAX_COUNT;
            i += 1;
        }
        else if (strcmp(argv[i], "--seed") == 0 && i + 1 < argc)
        {
            valid = valid && executable_benchmark_parse_u64(argv[i + 1], &seed);
            i += 1;
        }
        else if (strcmp(argv[i], "--only") == 0 && i + 1 < argc)
        {
            only = argv[i + 1];
            valid = valid && (strcmp(only, "kernels") == 0 || strcmp(only, "hash") == 0 || strcmp(only, "links") == 0 || strcmp(only, "dynamic") == 0 ||
                              strcmp(only, "static") == 0 || strcmp(only, "static-pie") == 0 || strcmp(only, "shared") == 0 || strcmp(only, "unwind") == 0 || strcmp(only, "references") == 0);
            i += 1;
        }
        else if (strcmp(argv[i], "--tls") == 0 && i + 1 < argc)
        {
            tls = argv[i + 1];
            valid = valid && (strcmp(tls, "general") == 0 || strcmp(tls, "local") == 0 || strcmp(tls, "imported") == 0 || strcmp(tls, "control") == 0);
            i += 1;
        }
        else if (strcmp(argv[i], "--after-scalar") == 0 && i + 1 < argc)
        {
            valid = valid && executable_benchmark_parse_u64(argv[i + 1], &after_scalar) && after_scalar <= 1000;
            i += 1;
        }
        else
        {
            valid = false;
        }
    }
    // An imported probe reaches libc.so.6's errno, which only a dynamic PIE's probes relax (a shared library's would read
    // another value than the probe checks), and the control is the dynamic PIEs' rows' alone.
    const bool shared_tls = tls != 0 && (strcmp(tls, "general") == 0 || strcmp(tls, "local") == 0);
    valid = valid && (tls == 0 || (only != 0 && (strcmp(only, "dynamic") == 0 || (strcmp(only, "shared") == 0 && shared_tls))));
    const bool writes = only == 0 || (strcmp(only, "kernels") != 0 && strcmp(only, "hash") != 0 && strcmp(only, "unwind") != 0 && strcmp(only, "references") != 0);
    LaneTeam team = { 0 };
    const bool started = valid && writes && lane_team_start(&team, (uint32_t)lanes, 0);
    int result = 1;
    if (!valid)
    {
        fprintf(stderr, "usage: benchmark-executable [--directory PATH] [--functions LIST] [--lanes N] [--seed N] [--only "
                        "kernels|hash|unwind|references|links|dynamic|static|static-pie|shared] [--tls control|general|local|imported (with --only dynamic, or general|local "
                        "with --only shared)] [--after-scalar MS]\n");
    }
    else if (writes && !started)
    {
        fprintf(stderr, "benchmark-executable: can't start output lanes\n");
    }
    else
    {
        bool passed = true;
        executable_benchmark_ramp();
        if (after_scalar != 0)
        {
            printf("Each complete writer sample after %llu ms of scalar fixup classification.\n", (unsigned long long)after_scalar);
        }
        uint64_t state = seed;
        if (writes)
        {
            printf("Output lanes: %u; one group for all writes, startup and shutdown outside the write timings\n", (uint32_t)lanes);
        }
        if (only == 0 || strcmp(only, "kernels") == 0)
        {
            printf("Patch kernels:\n");
            passed = executable_benchmark_kernel_case(64ull << 10, 2000, 10000, 2000, &state) && passed;
            passed = executable_benchmark_kernel_case(1ull << 20, 30000, 100000, 100, &state) && passed;
            passed = executable_benchmark_kernel_case(64ull << 20, 2000000, 1000000, 3, &state) && passed;
        }
        if (only == 0 || strcmp(only, "hash") == 0)
        {
            printf("Chunk hash:\n");
            executable_benchmark_hash(&state);
        }
        if (only == 0 || strcmp(only, "unwind") == 0)
        {
            static const uint32_t sizes[] = { 1, 2, 3, 4, 8, 16, 17, 32, 64, 256, 1024 };
            printf("Unwind tables:\n");
            for (uint32_t shape = 0; shape < EXECUTABLE_BENCHMARK_FRAMES_SHAPES; shape += 1)
            {
                for (uint32_t size = 0; size < BUSTER_ARRAY_LENGTH(sizes); size += 1)
                {
                    passed = executable_benchmark_frames((ExecutableBenchmarkFrameShape)shape, sizes[size]) && passed;
                }
            }
        }
        if (only == 0 || strcmp(only, "references") == 0)
        {
            static const uint32_t others[] = { 1, 2, 3, 4, 8, 16 };
            printf("Symbols' references:\n");
            passed = executable_benchmark_references(EXECUTABLE_BENCHMARK_REFERENCE_TLS, 0, 1) && passed;
            for (uint32_t kind = 0; kind < EXECUTABLE_BENCHMARK_REFERENCE_KINDS; kind += 1)
            {
                for (uint32_t every = 1; every <= 4; every += 3)
                {
                    for (uint32_t count = 0; count < BUSTER_ARRAY_LENGTH(others); count += 1)
                    {
                        passed = executable_benchmark_references((ExecutableBenchmarkReferenceKind)kind, others[count], every) && passed;
                    }
                }
            }
        }
        for (uint32_t i = 0; (only == 0 || strcmp(only, "links") == 0) && i < program_count; i += 1)
        {
            passed = executable_benchmark_link(directory, functions[i], (uint32_t)lanes, seed, 0, 0, after_scalar) && passed;
        }
        // The same sizes as dynamic PIEs, against the system's runtime.
        Runtime runtime;
        const bool dynamic = only == 0 || strcmp(only, "links") == 0 || strcmp(only, "dynamic") == 0;
        const RuntimeError imported = dynamic ? runtime_import(&runtime) : RUNTIME_ERROR_NONE;
        if (dynamic && imported != RUNTIME_ERROR_NONE)
        {
            fprintf(stderr, "the runtime didn't import: error %d, %s\n", (int)imported, runtime.failed_file);
            passed = false;
        }
        // Then with a TLS probe per worker, which the writer relaxes (#515): each mode, or --tls's alone.
        static const char* const tls_modes[] = { 0, "control", "general", "local", "imported" };
        for (uint32_t mode = 0; dynamic && imported == RUNTIME_ERROR_NONE && mode < BUSTER_ARRAY_LENGTH(tls_modes); mode += 1)
        {
            const bool runs = tls == 0 || (tls_modes[mode] != 0 && strcmp(tls_modes[mode], tls) == 0);
            for (uint32_t i = 0; runs && i < program_count; i += 1)
            {
                passed = executable_benchmark_link(directory, functions[i], (uint32_t)lanes, seed, &runtime, tls_modes[mode], after_scalar) && passed;
            }
        }
        if (dynamic)
        {
            runtime_release(&runtime);
        }
        // And as static executables and as static PIEs, against the system's static runtimes.
        for (uint32_t kind = 0; kind < 2; kind += 1)
        {
            const char* name = kind == 0 ? "static" : "static-pie";
            Runtime static_runtime;
            const bool statics = only == 0 || strcmp(only, "links") == 0 || strcmp(only, name) == 0;
            const RuntimeError static_imported =
                statics ? (kind == 0 ? runtime_import_static(&static_runtime) : runtime_import_static_pie(&static_runtime)) : RUNTIME_ERROR_NONE;
            if (statics && static_imported != RUNTIME_ERROR_NONE)
            {
                fprintf(stderr, "the %s runtime didn't import: error %d, %s\n", name, (int)static_imported, static_runtime.failed_file);
                passed = false;
            }
            for (uint32_t i = 0; statics && static_imported == RUNTIME_ERROR_NONE && i < program_count; i += 1)
            {
                passed = executable_benchmark_link(directory, functions[i], (uint32_t)lanes, seed, &static_runtime, 0, after_scalar) && passed;
            }
            if (statics)
            {
                runtime_release(&static_runtime);
            }
        }
        // And as shared libraries, against the system's shared library's runtime.
        Runtime shared_runtime;
        const bool libraries = only == 0 || strcmp(only, "links") == 0 || strcmp(only, "shared") == 0;
        const RuntimeError shared_imported = libraries ? runtime_import_shared(&shared_runtime) : RUNTIME_ERROR_NONE;
        if (libraries && shared_imported != RUNTIME_ERROR_NONE)
        {
            fprintf(stderr, "the shared library's runtime didn't import: error %d, %s\n", (int)shared_imported, shared_runtime.failed_file);
            passed = false;
        }
        for (uint32_t i = 0; libraries && shared_imported == RUNTIME_ERROR_NONE && i < program_count; i += 1)
        {
            passed = executable_benchmark_link(directory, functions[i], (uint32_t)lanes, seed, &shared_runtime, tls, after_scalar) && passed;
        }
        if (libraries)
        {
            runtime_release(&shared_runtime);
        }
        result = passed ? 0 : 1;
    }
    if (started)
    {
        lane_team_stop(&team);
    }
    return result;
}

