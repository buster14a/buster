// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// buster-cc's start-up (#4961): the driver runs before glibc has initialised, and glibc starts late, in place, the
// first time something needs it.
//
// Linked with -Wl,-e,wf_cc_start, the kernel enters wf_cc_start instead of crt1's _start, which runs the driver. The
// engine reaches the kernel by itself (os.h) and the memory and string functions below need no start-up, so an ordinary
// compile ends in exit_group having run none of glibc. The first call of a gated glibc function (a diagnostic, the
// allocator, threads) saves the compile's registers and calls __libc_start_main, as crt1's _start does, with the kernel's
// arguments but on the stack in use, below the compile's frames: glibc initialises, calls main, and main returns to the
// saved compile, which carries on with glibc ready, over the frames of __libc_start_main, to which nothing returns.
// Without the linker flag the program starts as any other does and main runs the driver.
//
// On the 9700X a static glibc program that only returns costs 0.168 M cycles and 26 page faults a process, and one
// that enters at its own symbol and exits 0.029 M and 1.
//
// Either way in, the first C is baseline x86-64 (BUSTER_HOST_BASELINE, cpu.h) and asks the CPU which version
// of the engine it runs before any of the engine's code does (#5672): a CPU or OS without this build's AVX-512 gets a
// line on standard error and exit status 1, not SIGILL. The including driver names itself in BUSTER_WF_CC_TOOL.

#include <cpuid.h>
// cpu's functions stay inside the program, as `static` ones do (docs/modules.md, "Programs that are still one file").
#pragma clang attribute push(__attribute__((internal_linkage)), apply_to = function)
#include <buster/cpu.c>
#pragma clang attribute pop

static int wf_cc_main(int argc, char** argv);

// The kernel's stack pointer at entry (argc, then argv, envp and the auxiliary vector), and the compile's while glibc
// starts.
#ifndef BUSTER_WF_USE_STATIC_FRONT // a driver with a front defines it before that
__attribute__((used)) static uintptr_t* wf_cc_entry_sp;
#endif
__attribute__((used)) static uintptr_t wf_cc_resume_sp;
BUSTER_MAYBE_UNUSED static char* const* wf_cc_envp;

// ftlc's programs have its own library and its own start, and its assembler knows no symbols in a naked function: main runs the driver there.
#if !defined(__FTLC__)
// __libc_start_main(main, argc, argv, init, fini, rtld_fini, stack_end), the last of them on the stack. glibc finds the
// environment and the auxiliary vector behind argv.
__attribute__((naked, noinline, used)) static void wf_cc_enter_glibc(void)
{
    __asm__("pushq %rbx\n"
            "pushq %rbp\n"
            "pushq %r12\n"
            "pushq %r13\n"
            "pushq %r14\n"
            "pushq %r15\n"
            "movq %rsp, wf_cc_resume_sp(%rip)\n"
            "movq wf_cc_entry_sp(%rip), %rax\n"
            "leaq main(%rip), %rdi\n"
            "movl (%rax), %esi\n"
            "leaq 8(%rax), %rdx\n"
            "xorl %ecx, %ecx\n"
            "xorl %r8d, %r8d\n"
            "xorl %r9d, %r9d\n"
            "xorl %ebp, %ebp\n"
            "andq $-16, %rsp\n"
            "pushq %rax\n"
            "pushq %rax\n"
            "call __libc_start_main\n"
            "hlt\n");
}

__attribute__((naked, noinline, noreturn, used)) static void wf_cc_resume(void)
{
    __asm__("movq wf_cc_resume_sp(%rip), %rsp\n"
            "popq %r15\n"
            "popq %r14\n"
            "popq %r13\n"
            "popq %r12\n"
            "popq %rbp\n"
            "popq %rbx\n"
            "ret\n");
}

#ifdef BUSTER_WF_USE_STATIC_FRONT
// Runs a function on another stack, which starts below TOP, and returns what it returns.
__attribute__((naked, noinline)) static int wf_cc_call_on(const void* argument, int (*function)(const void*), void* top)
{
    __asm__("pushq %rbx\n"
            "movq %rsp, %rbx\n"
            "movq %rdx, %rsp\n"
            "callq *%rsi\n"
            "movq %rbx, %rsp\n"
            "popq %rbx\n"
            "ret\n");
}
#endif

// Returns once main has come back here with glibc initialised.
BUSTER_WF_COLD static void wf_cc_start_glibc(void)
{
    // The naked trampoline runs all of glibc's start-up; a call through a pointer the optimizer cannot see has the
    // C convention's clobbers, which is what -enable-ipra must assume of it.
    void (*volatile enter)(void) = wf_cc_enter_glibc;
    enter();
    wf_libc_late = false;
}

#ifdef BUSTER_WF_USE_STATIC_FRONT
// Mark the .bss PT_LOAD segment holding wf_cc_front MADV_NOHUGEPAGE from the kernel's auxv before touching any .bss
// byte, so THP=always hosts do not auto-promote unused 2 MiB slots on small units (#5349).
static void wf_cc_nohuge_bss(const uintptr_t* entry_sp, uintptr_t target)
{
    const uintptr_t* sp = entry_sp + 2u + entry_sp[0];
    while (*sp != 0u)
    {
        sp += 1u;
    }
    sp += 1u;
    uintptr_t phdr_addr = 0u;
    uintptr_t phnum = 0u;
    while (sp[0] != 0u)
    {
        if (sp[0] == 3u)
        {
            phdr_addr = sp[1];
        }
        else if (sp[0] == 5u)
        {
            phnum = sp[1];
        }
        sp += 2u;
    }
    const Elf64_Phdr* const phdrs = (const Elf64_Phdr*)phdr_addr;
    uintptr_t bias = 0u;
    for (uintptr_t i = 0u; phdrs != NULL && i < phnum; i += 1u)
    {
        if (phdrs[i].p_type == PT_PHDR)
        {
            bias = phdr_addr - (uintptr_t)phdrs[i].p_vaddr;
        }
    }
    for (uintptr_t i = 0u; phdrs != NULL && i < phnum; i += 1u)
    {
        const uintptr_t seg_lo = bias + (uintptr_t)phdrs[i].p_vaddr;
        const uintptr_t seg_hi = seg_lo + (uintptr_t)phdrs[i].p_memsz;
        if (phdrs[i].p_type == PT_LOAD && seg_lo <= target && target < seg_hi)
        {
            const uintptr_t bss_lo = (seg_lo + (uintptr_t)phdrs[i].p_filesz) & ~(uintptr_t)4095u;
            const uintptr_t bss_hi = (seg_hi + 4095u) & ~(uintptr_t)4095u;
            if (bss_hi > bss_lo)
            {
                (void)wf_sys_call3(SYS_madvise, (long)bss_lo, (long)(bss_hi - bss_lo), MADV_NOHUGEPAGE);
            }
        }
    }
}
#endif

// The driver on this build's version of the engine, once wf_cc_start_c has found that the CPU runs it. wf_cc_start
// calls it on the stack it aligned, not under wf_cc_start_c's frame: the driver's locals keep their place in their
// 64-byte lines whatever the check's code is.
__attribute__((noreturn, noinline, used)) static void wf_cc_start_engine(uintptr_t* entry_sp)
{
#ifdef BUSTER_WF_USE_STATIC_FRONT
    wf_cc_nohuge_bss(entry_sp, (uintptr_t)&wf_cc_front);
#endif
    wf_cc_entry_sp = entry_sp;
    wf_cc_envp = (char* const*)(entry_sp + 2u + entry_sp[0]);
    wf_libc_late = true;
    wf_libc_late_environment = (char**)(entry_sp + 1u + entry_sp[0] + 1u);
    wf_libc_late_init = wf_cc_start_glibc;
    const int code = wf_cc_main((int)entry_sp[0], (char**)(entry_sp + 1));
    if (wf_libc_late)
    {
        wf_sys_exit(code);
    }
    exit(code);
}

// The process's first C: baseline x86-64 until the CPU is known to run this build's version of the engine (#5672).
// Returns the frame the engine starts from, or doesn't return. A leading --host-tier=NAME is dropped by moving the
// kernel's frame up a word: argc and argv[0] over it, with argv's rest, the environment and the auxiliary vector
// where they were, which is the frame glibc's late start then reads.
BUSTER_HOST_BASELINE __attribute__((used)) static uintptr_t* wf_cc_start_c(uintptr_t* entry_sp)
{
    bool forced = false;
    const HostTier tier = host_tier_start(BUSTER_WF_CC_TOOL, (int)entry_sp[0], (char**)(entry_sp + 1), &forced);
#if defined(BUSTER_HOST_ISA_ZEN5)
    if (tier != HOST_TIER_ZEN5)
    {
        if (tier == HOST_TIER_V3)
        {
            host_tier_unbuilt(BUSTER_WF_CC_TOOL);
        }
        host_tier_exit(1);
    }
#else
    if (tier == HOST_TIER_NONE || (forced && tier == HOST_TIER_ZEN5))
    {
        if (forced && tier == HOST_TIER_ZEN5)
        {
            host_tier_unbuilt_zen5(BUSTER_WF_CC_TOOL);
        }
        host_tier_exit(1);
    }
#endif
    if (forced)
    {
        const uintptr_t program = entry_sp[1];
        entry_sp[1] = entry_sp[0] - 1u;
        entry_sp[2] = program;
        entry_sp += 1;
    }
    return entry_sp;
}

__attribute__((naked, noreturn, used)) void wf_cc_start(void);
void wf_cc_start(void)
{
    __asm__("xorl %ebp, %ebp\n"
            "movq %rsp, %rdi\n"
            "andq $-64, %rsp\n"
            "call wf_cc_start_c\n"
            "movq %rax, %rdi\n"
            "call wf_cc_start_engine\n"
            "ud2\n");
}
#endif

// The driver of a link without -Wl,-e,wf_cc_start, where main is the first of this unit's code and checks the CPU.
BUSTER_HOST_BASELINE __attribute__((noinline)) static int wf_cc_main_checked(int argc, char** argv)
{
    int result = 1;
    bool forced = false;
    const HostTier tier = host_tier_start(BUSTER_WF_CC_TOOL, argc, argv, &forced);
#if defined(BUSTER_HOST_ISA_ZEN5)
    if (tier == HOST_TIER_ZEN5)
    {
        if (forced)
        {
            argv[1] = argv[0];
        }
        result = wf_cc_main(forced ? argc - 1 : argc, forced ? argv + 1 : argv);
    }
    else if (tier == HOST_TIER_V3)
    {
        host_tier_unbuilt(BUSTER_WF_CC_TOOL);
    }
#else
    if (tier == HOST_TIER_V3 || (!forced && tier == HOST_TIER_ZEN5))
    {
        if (forced)
        {
            argv[1] = argv[0];
        }
        result = wf_cc_main(forced ? argc - 1 : argc, forced ? argv + 1 : argv);
    }
    else if (forced && tier == HOST_TIER_ZEN5)
    {
        host_tier_unbuilt_zen5(BUSTER_WF_CC_TOOL);
    }
#endif
    return result;
}

// The pages that app/cc.ld has around what glibc's start writes and nothing changes afterwards. Other links have none.
__attribute__((weak)) extern char wf_cc_protected[];
__attribute__((weak)) extern char wf_cc_protected_end[];

// Makes them read-only, as glibc's start does in a program that is linked with `-z relro`, or ends the process, as that does. lld gives those pages a
// segment of their own then, for which every process pays, also one that never starts glibc.
BUSTER_HOST_BASELINE __attribute__((noinline)) static void wf_cc_protect(void)
{
    const uintptr_t start = (uintptr_t)wf_cc_protected;
    const uintptr_t end = (uintptr_t)wf_cc_protected_end;
    if (start != end && wf_sys_call3(SYS_mprotect, (long)start, (long)(end - start), PROT_READ) != 0)
    {
        host_tier_error(BUSTER_WF_CC_TOOL, "what glibc's start has written can't be made read-only");
        host_tier_exit(1);
    }
}

// Entered by glibc: at its late start, to return into the compile that started it, or as any program's main when the
// link has no -Wl,-e,wf_cc_start. Baseline code as the rest of the start is, but in .text, at the size it had before
// the check: the memory functions below keep their addresses.
BUSTER_HOST_BASELINE_CODE int main(int argc, char** argv, char** envp)
{
    int result = 0;
    wf_cc_protect();
#if !defined(__FTLC__)
    if (wf_cc_resume_sp != 0u)
    {
        wf_cc_resume();
    }
    else
#endif
    {
        wf_cc_envp = envp;
        result = wf_cc_main_checked(argc, argv);
    }
    return result;
}

// The memory and string functions, for the calls the compiler emits by name and the engine's own: glibc's are
// IFUNCs, relocated by its start-up. Every size class loads all it stores before its first store, so memcpy and
// memmove are one function; a string is read in aligned 64-byte blocks, which never reach into a page the string
// does not.
#define BUSTER_WF_CC_LIBC __attribute__((noinline, no_builtin))

BUSTER_WF_CC_LIBC void* memmove(void* destination, const void* source, size_t count)
{
    uint8_t* const d = (uint8_t*)destination;
    const uint8_t* const s = (const uint8_t*)source;
    if (count <= 64u)
    {
        const __mmask64 keep = _cvtu64_mask64(_bzhi_u64(~UINT64_C(0), (uint32_t)count));
        _mm512_mask_storeu_epi8(d, keep, _mm512_maskz_loadu_epi8(keep, s));
    }
    else if (count <= 128u)
    {
        const __m512i head = _mm512_loadu_si512(s);
        const __m512i tail = _mm512_loadu_si512(s + count - 64u);
        _mm512_storeu_si512(d, head);
        _mm512_storeu_si512(d + count - 64u, tail);
    }
    else if (count <= 256u)
    {
        const __m512i head0 = _mm512_loadu_si512(s);
        const __m512i head1 = _mm512_loadu_si512(s + 64u);
        const __m512i tail0 = _mm512_loadu_si512(s + count - 128u);
        const __m512i tail1 = _mm512_loadu_si512(s + count - 64u);
        _mm512_storeu_si512(d, head0);
        _mm512_storeu_si512(d + 64u, head1);
        _mm512_storeu_si512(d + count - 128u, tail0);
        _mm512_storeu_si512(d + count - 64u, tail1);
    }
    else
    {
        const __m512i head0 = _mm512_loadu_si512(s);
        const __m512i head1 = _mm512_loadu_si512(s + 64u);
        const __m512i head2 = _mm512_loadu_si512(s + 128u);
        const __m512i head3 = _mm512_loadu_si512(s + 192u);
        const __m512i tail0 = _mm512_loadu_si512(s + count - 256u);
        const __m512i tail1 = _mm512_loadu_si512(s + count - 192u);
        const __m512i tail2 = _mm512_loadu_si512(s + count - 128u);
        const __m512i tail3 = _mm512_loadu_si512(s + count - 64u);
        if ((uintptr_t)d - (uintptr_t)s >= count)
        {
            // The destination is below the source or clear of it: upwards, in destination-aligned blocks.
            for (size_t at = 64u - ((uintptr_t)d & 63u); at + 256u < count; at += 256u)
            {
                const __m512i block0 = _mm512_loadu_si512(s + at);
                const __m512i block1 = _mm512_loadu_si512(s + at + 64u);
                const __m512i block2 = _mm512_loadu_si512(s + at + 128u);
                const __m512i block3 = _mm512_loadu_si512(s + at + 192u);
                _mm512_store_si512(d + at, block0);
                _mm512_store_si512(d + at + 64u, block1);
                _mm512_store_si512(d + at + 128u, block2);
                _mm512_store_si512(d + at + 192u, block3);
            }
        }
        else
        {
            // The destination overlaps the source from above: downwards.
            for (size_t at = count - ((uintptr_t)(d + count) & 63u); at > 256u; at -= 256u)
            {
                const __m512i block0 = _mm512_loadu_si512(s + at - 256u);
                const __m512i block1 = _mm512_loadu_si512(s + at - 192u);
                const __m512i block2 = _mm512_loadu_si512(s + at - 128u);
                const __m512i block3 = _mm512_loadu_si512(s + at - 64u);
                _mm512_store_si512(d + at - 256u, block0);
                _mm512_store_si512(d + at - 192u, block1);
                _mm512_store_si512(d + at - 128u, block2);
                _mm512_store_si512(d + at - 64u, block3);
            }
        }
        _mm512_storeu_si512(d, head0);
        _mm512_storeu_si512(d + 64u, head1);
        _mm512_storeu_si512(d + 128u, head2);
        _mm512_storeu_si512(d + 192u, head3);
        _mm512_storeu_si512(d + count - 256u, tail0);
        _mm512_storeu_si512(d + count - 192u, tail1);
        _mm512_storeu_si512(d + count - 128u, tail2);
        _mm512_storeu_si512(d + count - 64u, tail3);
    }
    return destination;
}

void* memcpy(void* restrict destination, const void* restrict source, size_t count) __attribute__((alias("memmove")));

BUSTER_WF_CC_LIBC void* memset(void* destination, int value, size_t count)
{
    uint8_t* const d = (uint8_t*)destination;
    const __m512i fill = _mm512_set1_epi8((char)value);
    if (count <= 64u)
    {
        _mm512_mask_storeu_epi8(d, _cvtu64_mask64(_bzhi_u64(~UINT64_C(0), (uint32_t)count)), fill);
    }
    else if (count <= 128u)
    {
        _mm512_storeu_si512(d, fill);
        _mm512_storeu_si512(d + count - 64u, fill);
    }
    else if (count <= 256u)
    {
        _mm512_storeu_si512(d, fill);
        _mm512_storeu_si512(d + 64u, fill);
        _mm512_storeu_si512(d + count - 128u, fill);
        _mm512_storeu_si512(d + count - 64u, fill);
    }
    else
    {
        _mm512_storeu_si512(d, fill);
        for (size_t at = 64u - ((uintptr_t)d & 63u); at + 256u < count; at += 256u)
        {
            _mm512_store_si512(d + at, fill);
            _mm512_store_si512(d + at + 64u, fill);
            _mm512_store_si512(d + at + 128u, fill);
            _mm512_store_si512(d + at + 192u, fill);
        }
        _mm512_storeu_si512(d + count - 256u, fill);
        _mm512_storeu_si512(d + count - 192u, fill);
        _mm512_storeu_si512(d + count - 128u, fill);
        _mm512_storeu_si512(d + count - 64u, fill);
    }
    return destination;
}

// The difference of the first bytes that differ, or 0: bcmp, which only asks whether there is one, is the same.
BUSTER_WF_CC_LIBC int memcmp(const void* left, const void* right, size_t count)
{
    const uint8_t* const a = (const uint8_t*)left;
    const uint8_t* const b = (const uint8_t*)right;
    uint64_t differ;
    size_t at = 0u;
    if (count <= 64u)
    {
        const __mmask64 keep = _cvtu64_mask64(_bzhi_u64(~UINT64_C(0), (uint32_t)count));
        differ = _cvtmask64_u64(_mm512_mask_cmpneq_epu8_mask(keep, _mm512_maskz_loadu_epi8(keep, a), _mm512_maskz_loadu_epi8(keep, b)));
    }
    else
    {
        differ = _cvtmask64_u64(_mm512_cmpneq_epu8_mask(_mm512_loadu_si512(a), _mm512_loadu_si512(b)));
        while (differ == 0u && at + 128u < count)
        {
            at += 64u;
            differ = _cvtmask64_u64(_mm512_cmpneq_epu8_mask(_mm512_loadu_si512(a + at), _mm512_loadu_si512(b + at)));
        }
        if (differ == 0u)
        {
            at = count - 64u;
            differ = _cvtmask64_u64(_mm512_cmpneq_epu8_mask(_mm512_loadu_si512(a + at), _mm512_loadu_si512(b + at)));
        }
    }
    int result = 0;
    if (differ != 0u)
    {
        const size_t first = at + (size_t)_tzcnt_u64(differ);
        result = (int)a[first] - (int)b[first];
    }
    return result;
}

int bcmp(const void* left, const void* right, size_t count) __attribute__((alias("memcmp")));

// Bit i of the result is set where the aligned 64-byte block's byte i equals `needle`'s.
static inline uint64_t wf_cc_block_equal(const uint8_t* block, __m512i needle)
{
    return _cvtmask64_u64(_mm512_cmpeq_epi8_mask(_mm512_load_si512((const void*)block), needle));
}

BUSTER_WF_CC_LIBC size_t strlen(const char* text)
{
    const uint32_t skew = (uint32_t)((uintptr_t)text & 63u);
    const uint8_t* block = (const uint8_t*)text - skew;
    const __m512i zero = _mm512_setzero_si512();
    uint64_t ends = wf_cc_block_equal(block, zero) >> skew << skew;
    while (ends == 0u)
    {
        block += 64u;
        ends = wf_cc_block_equal(block, zero);
    }
    return (size_t)(block - (const uint8_t*)text) + (size_t)_tzcnt_u64(ends);
}

BUSTER_WF_CC_LIBC void* memchr(const void* memory, int value, size_t count)
{
    const uint8_t* const start = (const uint8_t*)memory;
    const uint32_t skew = (uint32_t)((uintptr_t)start & 63u);
    const uint8_t* block = start - skew;
    const __m512i needle = _mm512_set1_epi8((char)value);
    void* result = NULL;
    if (count != 0u)
    {
        uint64_t hits = wf_cc_block_equal(block, needle) >> skew << skew;
        size_t scanned = 64u - skew;
        bool near = hits != 0u; // it is in the next four blocks: a header's whole text may be searched for what it doesn't have
        while (!near && scanned < count && count - scanned >= 256u)
        {
            const uint64_t first = wf_cc_block_equal(block + 64u, needle) | wf_cc_block_equal(block + 128u, needle);
            near = (first | wf_cc_block_equal(block + 192u, needle) | wf_cc_block_equal(block + 256u, needle)) != 0u;
            block += near ? 0u : 256u;
            scanned += near ? 0u : 256u;
        }
        while (hits == 0u && scanned < count)
        {
            block += 64u;
            hits = wf_cc_block_equal(block, needle);
            scanned += 64u;
        }
        if (hits != 0u)
        {
            const uint8_t* const hit = block + _tzcnt_u64(hits);
            result = (size_t)(hit - start) < count ? (void*)(uintptr_t)hit : NULL;
        }
    }
    return result;
}

// The first `value` at or before the terminator: looking for the terminator finds it.
BUSTER_WF_CC_LIBC char* strchr(const char* text, int value)
{
    const uint32_t skew = (uint32_t)((uintptr_t)text & 63u);
    const uint8_t* block = (const uint8_t*)text - skew;
    const __m512i zero = _mm512_setzero_si512();
    const __m512i needle = _mm512_set1_epi8((char)value);
    uint64_t stops = (wf_cc_block_equal(block, zero) | wf_cc_block_equal(block, needle)) >> skew << skew;
    while (stops == 0u)
    {
        block += 64u;
        stops = wf_cc_block_equal(block, zero) | wf_cc_block_equal(block, needle);
    }
    const uint8_t* const stop = block + _tzcnt_u64(stops);
    return *stop == (uint8_t)value ? (char*)(uintptr_t)stop : NULL;
}

BUSTER_WF_CC_LIBC char* strrchr(const char* text, int value)
{
    const uint32_t skew = (uint32_t)((uintptr_t)text & 63u);
    const uint8_t* block = (const uint8_t*)text - skew;
    const __m512i zero = _mm512_setzero_si512();
    const __m512i needle = _mm512_set1_epi8((char)value);
    uint64_t ends = wf_cc_block_equal(block, zero) >> skew << skew;
    uint64_t hits = wf_cc_block_equal(block, needle) >> skew << skew;
    const uint8_t* last = NULL;
    while (ends == 0u)
    {
        if (hits != 0u)
        {
            last = block + 63u - _lzcnt_u64(hits);
        }
        block += 64u;
        ends = wf_cc_block_equal(block, zero);
        hits = wf_cc_block_equal(block, needle);
    }
    // Up to and including the terminator.
    hits &= ends ^ (ends - 1u);
    if (hits != 0u)
    {
        last = block + 63u - _lzcnt_u64(hits);
    }
    return (char*)(uintptr_t)last;
}

// The difference of the first bytes that differ, up to the first terminator and the COUNT-th byte, or 0: 64 bytes at a time, and one where a
// string is near the end of a page, as the next page may not be there. A process compares its options with some 500 names.
static inline int wf_cc_compare(const char* left, const char* right, size_t count)
{
    const uint8_t* const a = (const uint8_t*)left;
    const uint8_t* const b = (const uint8_t*)right;
    size_t at = 0u;
    uint64_t stops = 0u;
    while (stops == 0u && at < count)
    {
        const bool near_end = ((uintptr_t)(a + at) & 4095u) > 4032u || ((uintptr_t)(b + at) & 4095u) > 4032u;
        const uint64_t keep = near_end ? 1u : ~UINT64_C(0);
        const __m512i x = _mm512_maskz_loadu_epi8(_cvtu64_mask64(keep), a + at);
        const __m512i y = _mm512_maskz_loadu_epi8(_cvtu64_mask64(keep), b + at);
        const __mmask64 same = _mm512_mask_cmpeq_epi8_mask(_mm512_test_epi8_mask(x, x), x, y); // and no terminator
        stops = ~_cvtmask64_u64(same) & keep;
        at += stops != 0u ? _tzcnt_u64(stops) : _mm_popcnt_u64(keep);
    }
    return stops != 0u && at < count ? (int)a[at] - (int)b[at] : 0;
}

BUSTER_WF_CC_LIBC int strcmp(const char* left, const char* right)
{
    return wf_cc_compare(left, right, SIZE_MAX);
}

BUSTER_WF_CC_LIBC int strncmp(const char* left, const char* right, size_t count)
{
    return wf_cc_compare(left, right, count);
}

BUSTER_WF_CC_LIBC char* strstr(const char* text, const char* pattern)
{
    const size_t pattern_length = strlen(pattern);
    const size_t text_length = strlen(text);
    char* result = NULL;
    if (pattern_length == 0u)
    {
        result = (char*)(uintptr_t)text;
    }
    else if (pattern_length <= text_length)
    {
        const char* const last = text + (text_length - pattern_length);
        const char* at = text;
        while (result == NULL && at != NULL && at <= last)
        {
            at = (const char*)memchr(at, pattern[0], (size_t)(last - at) + 1u);
            if (at != NULL)
            {
                if (memcmp(at, pattern, pattern_length) == 0)
                {
                    result = (char*)(uintptr_t)at;
                }
                at += 1;
            }
        }
    }
    return result;
}
