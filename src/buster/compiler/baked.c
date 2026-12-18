// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The baked tables (#590, baked.h). `bake-tables OUTPUT` writes this executable with its buster_baked section as the
// initializer leaves it, so that a command starts with x86_encode's templates built. (The x86 semantics' tables and
// the disassembler's were baked with them until #5383 deleted both.)
// build.sh runs it on each executable it links: it zeroes the section, runs the initializer, checks that it wrote
// nothing in the image's writable memory outside the section (but the GOT, which the loader may fill as functions are first called),
// and copies the section's bytes over its place in /proc/self/exe's. The file's GNU build ID is then recomputed over the
// baked bytes, since the linker's note is over the pre-bake file. A TSan or MSan PIE verifies the table bytes in a fresh
// process at a different address. Fuzzing PIEs, hosts that repeat the same mapping, and links without the section use
// the cold path (status 77).
//
// The baked file's tables are only read (#2886): where the link placed the section in a segment of its own, with the
// compiler's own relocated read-only data (.data.rel.ro.buster: the start order's link script,
// cmake/BusterStartOrder.cmake), the bake makes that segment read-only (bake_seal), so that the kernel maps it as it
// maps the read-only data, which the exit helper can ask to have in huge pages (lane.c's lane_exit_segments), rather
// than as private writable pages, which no huge page maps. A build of the tables in a process of such a file (this
// command's, or test-baked-tables') first makes the section's pages writable.
//
// `test-baked-tables` rebuilds and checks the tables in any executable, including a PIE: nothing written outside the section, a second build the same bytes as the first, and in a baked
// executable the first the bytes it started with, which are the file's, and its build ID. A link without the section
// fails this test rather than skipping it.
//
// Entry points: run_bake_command and run_baked_tables_test.

// OS-dependent includes
#include <elf.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <spawn.h>
#include <sys/wait.h>

extern char** environ;

#define BUSTER_BAKE_PAGE 4096
#define BUSTER_BAKE_REPORTED 16
#define BUSTER_BAKE_RANGES 16
#define BUSTER_BAKE_SKIPPED 77
#define BUSTER_BAKE_VERIFY_STAGED_PIE 78
// ThreadSanitizer and MemorySanitizer keep their runtimes' state (the metadata of the globals they instrument, among it)
// in the executable's .bss and write it as instrumented accesses run, so the initializers' writes outside buster_baked
// can't be told from theirs there. The outside check is the compiler's annotation of its tables, which every other build
// checks; these builds skip it and still check the section's bytes and, when baked, its file.
#if defined(__has_feature)
#if __has_feature(thread_sanitizer) || __has_feature(memory_sanitizer)
#define BUSTER_BAKE_RUNTIME_STATE 1
#endif
#endif
#ifndef BUSTER_BAKE_RUNTIME_STATE
#define BUSTER_BAKE_RUNTIME_STATE 0
#endif

#if BUSTER_BAKE_RUNTIME_STATE && !BUSTER_FUZZ_AVAILABLE
#define BUSTER_BAKE_PIE 1
#else
#define BUSTER_BAKE_PIE 0
#endif

extern char __start_buster_baked[] __attribute__((weak));
extern char __stop_buster_baked[] __attribute__((weak));

typedef struct BakeRange BakeRange;
struct BakeRange
{
    uintptr_t begin;
    uintptr_t end;
};

typedef struct BakeImage BakeImage;
struct BakeImage
{
    uint8_t* bytes;
    uint64_t length;
    uint64_t section_offset;
    bool position_independent;
    // The image's writable memory, at this process's addresses, and what the check leaves out of it: the section and
    // the GOT.
    BakeRange writable[BUSTER_BAKE_RANGES];
    uint32_t writable_count;
    BakeRange skipped[BUSTER_BAKE_RANGES];
    uint32_t skipped_count;
};

static uint64_t bake_section_size(void)
{
    return (uint64_t)(__stop_buster_baked - __start_buster_baked);
}

// Whether the byte at `address` is one the check leaves out.
static __attribute__((no_sanitize("address", "memory", "thread"))) bool bake_skipped(const BakeImage* image, uintptr_t address)
{
    bool skipped = false;
    for (uint32_t range = 0; range < image->skipped_count; range += 1)
    {
        skipped |= address >= image->skipped[range].begin && address < image->skipped[range].end;
    }
    return skipped;
}

// A hash of the bytes of [begin, end) that the check doesn't leave out, a page or less of the image's memory: 8 bytes
// at a time where the page has none it leaves out. It reads every byte, the sanitizers' redzones between globals in
// their builds among them, so they don't instrument it.
static __attribute__((no_sanitize("address", "memory", "thread"))) uint64_t bake_hash(const BakeImage* image, uintptr_t begin, uintptr_t end)
{
    bool overlaps = false;
    for (uint32_t range = 0; range < image->skipped_count; range += 1)
    {
        overlaps |= begin < image->skipped[range].end && end > image->skipped[range].begin;
    }
    uint64_t hash = 0x9e3779b97f4a7c15u;
    uintptr_t address = begin;
    while (address < end)
    {
        const bool word = !overlaps && (address & 7) == 0 && end - address >= 8;
        uint64_t value = 0;
        if (word)
        {
            value = *(const uint64_t*)address;
        }
        else
        {
            value = bake_skipped(image, address) ? 0 : *(const uint8_t*)address;
        }
        hash = (hash ^ value) * 0x100000001b3u;
        address += word ? 8 : 1;
    }
    return hash;
}

// The hash of each page's part of the writable ranges, in `hashes`, or with `before` the pages whose hash differs from
// it reported. Returns how many pages there are, or with `before` how many differ.
static uint64_t bake_hashes(const BakeImage* image, uint64_t* hashes, const uint64_t* before)
{
    uint64_t count = 0;
    uint64_t changed = 0;
    for (uint32_t range = 0; range < image->writable_count; range += 1)
    {
        uintptr_t begin = image->writable[range].begin;
        while (begin < image->writable[range].end)
        {
            const uintptr_t page_end = (begin & ~(uintptr_t)(BUSTER_BAKE_PAGE - 1)) + BUSTER_BAKE_PAGE;
            const uintptr_t end = page_end < image->writable[range].end ? page_end : image->writable[range].end;
            const uint64_t hash = hashes || before ? bake_hash(image, begin, end) : 0;
            if (hashes)
            {
                hashes[count] = hash;
            }
            if (before && before[count] != hash && changed < BUSTER_BAKE_REPORTED)
            {
                fprintf(stderr, "bake-tables: the initializers wrote the page at 0x%llx, outside buster_baked\n", (unsigned long long)begin);
            }
            changed += before && before[count] != hash;
            count += 1;
            begin = end;
        }
    }
    return before ? changed : count;
}

// Reads /proc/self/exe and finds the section's place in it, its writable segments and its GOT. Returns 0, 1 for an
// error, or BUSTER_BAKE_SKIPPED for a link without the section.
static int bake_read_image(BakeImage* image)
{
    int result = 0;
    const uintptr_t start = (uintptr_t)__start_buster_baked;
    const int file = open("/proc/self/exe", O_RDONLY | O_CLOEXEC);
    struct stat status;
    if (start == 0 || bake_section_size() == 0)
    {
        result = BUSTER_BAKE_SKIPPED;
    }
    else if (file < 0 || fstat(file, &status) != 0 || status.st_size < (off_t)sizeof(Elf64_Ehdr))
    {
        fprintf(stderr, "bake-tables: can't read /proc/self/exe\n");
        result = 1;
    }
    else
    {
        image->length = (uint64_t)status.st_size;
        // A verifier at the baker's mapping needs just the headers and table bytes. A private file mapping
        // also lets the baker edit its copy of the tables and build ID without changing the linked input.
        void* mapping = mmap(NULL, image->length, PROT_READ | PROT_WRITE, MAP_PRIVATE, file, 0);
        if (mapping == MAP_FAILED)
        {
            result = 1;
        }
        else
        {
            image->bytes = mapping;
        }
    }
    if (file >= 0)
    {
        close(file);
    }
    const Elf64_Ehdr* header = result == 0 ? (const Elf64_Ehdr*)image->bytes : NULL;
    const bool headers_fit = header && memcmp(header->e_ident, ELFMAG, SELFMAG) == 0 && header->e_ident[EI_CLASS] == ELFCLASS64 &&
                             (header->e_type == ET_EXEC || header->e_type == ET_DYN) && header->e_shentsize == sizeof(Elf64_Shdr) &&
                             header->e_phentsize == sizeof(Elf64_Phdr) && header->e_shnum != 0 && header->e_shstrndx < header->e_shnum &&
                             header->e_shoff <= image->length && (uint64_t)header->e_shnum * sizeof(Elf64_Shdr) <= image->length - header->e_shoff &&
                             header->e_phoff <= image->length && (uint64_t)header->e_phnum * sizeof(Elf64_Phdr) <= image->length - header->e_phoff;
    if (result == 0 && !headers_fit)
    {
        fprintf(stderr, "bake-tables: /proc/self/exe isn't an executable this command reads\n");
        result = 1;
    }
    const Elf64_Shdr* sections = result == 0 ? (const Elf64_Shdr*)(image->bytes + header->e_shoff) : NULL;
    const Elf64_Shdr* section = NULL;
    for (uint32_t index = 0; sections && index < header->e_shnum; index += 1)
    {
        const Elf64_Shdr* names = &sections[header->e_shstrndx];
        const bool named = names->sh_offset <= image->length && sections[index].sh_name < image->length - names->sh_offset &&
                           memchr(image->bytes + names->sh_offset + sections[index].sh_name, 0, image->length - names->sh_offset - sections[index].sh_name);
        const char* name = named ? (const char*)image->bytes + names->sh_offset + sections[index].sh_name : "";
        section = strcmp(name, "buster_baked") == 0 ? &sections[index] : section;
    }
    // The load bias: 0 at the fixed address an executable has, and where a PIE's loader put it.
    const uintptr_t bias = section ? start - section->sh_addr : 0;
    if (result == 0 && !(section && section->sh_type == SHT_PROGBITS && section->sh_size == bake_section_size() && section->sh_offset <= image->length &&
                         section->sh_size <= image->length - section->sh_offset))
    {
        fprintf(stderr, "bake-tables: /proc/self/exe's buster_baked section isn't the one this process maps\n");
        result = 1;
    }
    if (result == 0)
    {
        image->section_offset = section->sh_offset;
        image->position_independent = header->e_type == ET_DYN;
        image->skipped[0] = (BakeRange){ start, start + bake_section_size() };
        image->skipped_count = 1;
        for (uint32_t index = 0; index < header->e_shnum && result == 0; index += 1)
        {
            const Elf64_Shdr* names = &sections[header->e_shstrndx];
            const bool named = names->sh_offset <= image->length && sections[index].sh_name < image->length - names->sh_offset &&
                               memchr(image->bytes + names->sh_offset + sections[index].sh_name, 0, image->length - names->sh_offset - sections[index].sh_name);
            const char* name = named ? (const char*)image->bytes + names->sh_offset + sections[index].sh_name : "";
            if (strncmp(name, ".got", 4) == 0 && sections[index].sh_addr != 0)
            {
                if (image->skipped_count == BUSTER_BAKE_RANGES)
                {
                    fprintf(stderr, "bake-tables: more than %u GOT sections\n", (unsigned)BUSTER_BAKE_RANGES - 1);
                    result = 1;
                }
                else
                {
                    image->skipped[image->skipped_count] = (BakeRange){ bias + sections[index].sh_addr, bias + sections[index].sh_addr + sections[index].sh_size };
                    image->skipped_count += 1;
                }
            }
        }
        const Elf64_Phdr* segments = (const Elf64_Phdr*)(image->bytes + header->e_phoff);
        for (uint32_t index = 0; index < header->e_phnum && result == 0; index += 1)
        {
            if (segments[index].p_type == PT_LOAD && (segments[index].p_flags & PF_W))
            {
                if (image->writable_count == BUSTER_BAKE_RANGES)
                {
                    fprintf(stderr, "bake-tables: more than %u writable segments\n", (unsigned)BUSTER_BAKE_RANGES);
                    result = 1;
                }
                else
                {
                    image->writable[image->writable_count] = (BakeRange){ bias + segments[index].p_vaddr, bias + segments[index].p_vaddr + segments[index].p_memsz };
                    image->writable_count += 1;
                }
            }
        }
    }
    return result;
}

// Zeroes the section and runs the thirteen initializers, which must succeed and write nothing in the image's writable
// memory outside it (but the GOT). Returns whether they did. A TSan or MSan build checks the first part alone
// (BUSTER_BAKE_RUNTIME_STATE).
static bool bake_build(const BakeImage* image)
{
    const bool outside_checked = !BUSTER_BAKE_RUNTIME_STATE;
    const uint64_t pages = outside_checked ? bake_hashes(image, NULL, NULL) : 0;
    uint64_t* before = outside_checked ? malloc((pages + 1) * sizeof(uint64_t)) : NULL;
    bool valid = !outside_checked || before != NULL;
    if (valid && outside_checked)
    {
        bake_hashes(image, before, NULL);
    }
    // The section's pages, which a sealed file maps read-only (bake_seal), writable for the build.
    const uintptr_t first = (uintptr_t)__start_buster_baked & ~(uintptr_t)(BUSTER_BAKE_PAGE - 1);
    const uintptr_t last = ((uintptr_t)__stop_buster_baked + BUSTER_BAKE_PAGE - 1) & ~(uintptr_t)(BUSTER_BAKE_PAGE - 1);
    const bool writable = valid && mprotect((void*)first, last - first, PROT_READ | PROT_WRITE) == 0;
    if (valid && !writable)
    {
        fprintf(stderr, "bake-tables: can't make buster_baked's pages writable\n");
    }
    valid = writable;
    if (valid)
    {
        memset(__start_buster_baked, 0, bake_section_size());
        const bool built = x86_encoder_initialize();
        const uint64_t changed = outside_checked ? bake_hashes(image, NULL, before) : 0;
        valid = built && changed == 0;
        if (!valid)
        {
            fprintf(stderr, "bake-tables: %s\n", built ? "the initializers' state isn't all in buster_baked" : "an initializer failed");
        }
    }
    free(before);
    return valid;
}

// Whether `index`'s section of the image is one the bake makes read-only with the section (bake_seal): the section, or
// the compiler's relocated read-only data, which the start order's link script puts beside it.
static bool bake_sealed_section(const BakeImage* image, const Elf64_Shdr* sections, uint32_t index)
{
    const Elf64_Ehdr* header = (const Elf64_Ehdr*)image->bytes;
    const Elf64_Shdr* names = &sections[header->e_shstrndx];
    const bool named = names->sh_offset <= image->length && sections[index].sh_name < image->length - names->sh_offset &&
                       memchr(image->bytes + names->sh_offset + sections[index].sh_name, 0, image->length - names->sh_offset - sections[index].sh_name);
    const char* name = named ? (const char*)image->bytes + names->sh_offset + sections[index].sh_name : "";
    return strcmp(name, "buster_baked") == 0 || strcmp(name, ".data.rel.ro.buster") == 0;
}

// Makes the image's segment that holds the section read-only (#2886), where the link gave the section a segment of its
// own: a fixed-address executable's writable PT_LOAD with no zeroed tail, whose every allocated section is one
// bake_sealed_section names. Those sections' write flags go too. Any other layout (another linker's, a PIE's) stays as
// it is. Returns whether it sealed the segment.
static bool bake_seal(BakeImage* image)
{
    Elf64_Ehdr* header = (Elf64_Ehdr*)image->bytes;
    Elf64_Shdr* sections = (Elf64_Shdr*)(image->bytes + header->e_shoff);
    Elf64_Phdr* segments = (Elf64_Phdr*)(image->bytes + header->e_phoff);
    Elf64_Phdr* segment = NULL;
    for (uint32_t index = 0; index < header->e_phnum; index += 1)
    {
        const Elf64_Phdr* candidate = &segments[index];
        const bool holds = candidate->p_type == PT_LOAD && image->section_offset >= candidate->p_offset &&
                           image->section_offset - candidate->p_offset < candidate->p_filesz;
        segment = holds ? &segments[index] : segment;
    }
    bool sealable = !image->position_independent && segment && (segment->p_flags & PF_W) && segment->p_filesz == segment->p_memsz;
    for (uint32_t index = 0; sealable && index < header->e_shnum; index += 1)
    {
        const Elf64_Shdr* section = &sections[index];
        const bool thread_zeroed = (section->sh_flags & SHF_TLS) && section->sh_type == SHT_NOBITS;
        const bool inside = (section->sh_flags & SHF_ALLOC) && !thread_zeroed && section->sh_size != 0 && section->sh_addr < segment->p_vaddr + segment->p_memsz &&
                            section->sh_addr + section->sh_size > segment->p_vaddr;
        sealable = !inside || bake_sealed_section(image, sections, index);
    }
    if (sealable)
    {
        segment->p_flags &= ~(uint32_t)PF_W;
        for (uint32_t index = 0; index < header->e_shnum; index += 1)
        {
            const bool inside = (sections[index].sh_flags & SHF_ALLOC) && bake_sealed_section(image, sections, index) &&
                                sections[index].sh_addr >= segment->p_vaddr && sections[index].sh_addr < segment->p_vaddr + segment->p_memsz;
            sections[index].sh_flags &= inside ? ~(uint64_t)SHF_WRITE : ~(uint64_t)0;
        }
    }
    return sealable;
}

// Writes `length` bytes to a new file at `path` with the mode `mode`.
static bool bake_write(const char* path, const uint8_t* bytes, uint64_t length, mode_t mode)
{
    const int file = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, mode);
    uint64_t done = 0;
    while (file >= 0 && done < length)
    {
        const ssize_t wrote = write(file, bytes + done, length - done);
        done = wrote > 0 ? done + (uint64_t)wrote : length + 1;
    }
    const bool closed = file >= 0 && close(file) == 0;
    return closed && done == length && chmod(path, mode) == 0;
}

typedef struct BakeBuildId BakeBuildId;
struct BakeBuildId
{
    uint8_t* bytes;
    uint64_t length;
};

// Finds the GNU build ID note's descriptor in the file image. Returns false for a malformed note, and true with no
// bytes when the link has none.
static bool bake_find_build_id(const BakeImage* image, BakeBuildId* build_id)
{
    *build_id = (BakeBuildId){ 0 };
    const Elf64_Ehdr* header = (const Elf64_Ehdr*)image->bytes;
    bool result = image->length >= sizeof(Elf64_Ehdr) && header->e_shoff <= image->length &&
                  (uint64_t)header->e_shnum * sizeof(Elf64_Shdr) <= image->length - header->e_shoff && header->e_shstrndx < header->e_shnum;
    const Elf64_Shdr* sections = result ? (const Elf64_Shdr*)(image->bytes + header->e_shoff) : NULL;
    const Elf64_Shdr* names = result ? &sections[header->e_shstrndx] : NULL;
    result = result && names->sh_offset <= image->length;
    bool found = false;
    for (uint32_t index = 0; result && !found && index < header->e_shnum; index += 1)
    {
        const Elf64_Shdr* section = &sections[index];
        const bool named = section->sh_name < image->length - names->sh_offset &&
                           memchr(image->bytes + names->sh_offset + section->sh_name, 0, image->length - names->sh_offset - section->sh_name);
        if (!named || strcmp((const char*)image->bytes + names->sh_offset + section->sh_name, ".note.gnu.build-id") != 0)
        {
            continue;
        }
        found = true;
        result = section->sh_offset <= image->length && section->sh_size <= image->length - section->sh_offset;
        bool parsed = false;
        uint64_t at = result ? section->sh_offset : 0;
        const uint64_t end = result ? section->sh_offset + section->sh_size : 0;
        while (result && !parsed && at + sizeof(Elf64_Nhdr) <= end)
        {
            const Elf64_Nhdr* note = (const Elf64_Nhdr*)(image->bytes + at);
            const uint64_t name = at + sizeof(Elf64_Nhdr);
            const uint64_t descriptor = (name + note->n_namesz + 3) & ~(uint64_t)3;
            const uint64_t next = (descriptor + note->n_descsz + 3) & ~(uint64_t)3;
            result = descriptor >= name && next <= end;
            if (result && note->n_type == NT_GNU_BUILD_ID && note->n_namesz == 4 && memcmp(image->bytes + name, "GNU", 4) == 0)
            {
                build_id->bytes = image->bytes + descriptor;
                build_id->length = note->n_descsz;
                parsed = true;
            }
            at = next;
        }
        result = result && parsed;
    }
    return result;
}

// SHA-256 (FIPS 180-4), for the baked file's build ID.
#define BUSTER_BAKE_KEY_BYTES 32

typedef struct BakeHash BakeHash;
struct BakeHash
{
    uint32_t state[8];
    uint8_t block[64];
    uint64_t length;
};

typedef struct BakeKey BakeKey;
struct BakeKey
{
    uint8_t bytes[BUSTER_BAKE_KEY_BYTES];
};

static const uint32_t bake_sha256_constants[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};

static uint32_t bake_rotate(uint32_t value, uint32_t bits)
{
    return (value >> bits) | (value << (32 - bits));
}

static void bake_sha256_block(uint32_t* state, const uint8_t* block)
{
    uint32_t words[64];
    for (uint32_t i = 0; i < 16; i += 1)
    {
        words[i] = (uint32_t)block[4 * i] << 24 | (uint32_t)block[4 * i + 1] << 16 | (uint32_t)block[4 * i + 2] << 8 | (uint32_t)block[4 * i + 3];
    }
    for (uint32_t i = 16; i < 64; i += 1)
    {
        const uint32_t s0 = bake_rotate(words[i - 15], 7) ^ bake_rotate(words[i - 15], 18) ^ (words[i - 15] >> 3);
        const uint32_t s1 = bake_rotate(words[i - 2], 17) ^ bake_rotate(words[i - 2], 19) ^ (words[i - 2] >> 10);
        words[i] = words[i - 16] + s0 + words[i - 7] + s1;
    }
    uint32_t a = state[0];
    uint32_t b = state[1];
    uint32_t c = state[2];
    uint32_t d = state[3];
    uint32_t e = state[4];
    uint32_t f = state[5];
    uint32_t g = state[6];
    uint32_t h = state[7];
    for (uint32_t i = 0; i < 64; i += 1)
    {
        const uint32_t s1 = bake_rotate(e, 6) ^ bake_rotate(e, 11) ^ bake_rotate(e, 25);
        const uint32_t choice = (e & f) ^ (~e & g);
        const uint32_t first = h + s1 + choice + bake_sha256_constants[i] + words[i];
        const uint32_t s0 = bake_rotate(a, 2) ^ bake_rotate(a, 13) ^ bake_rotate(a, 22);
        const uint32_t majority = (a & b) ^ (a & c) ^ (b & c);
        const uint32_t second = s0 + majority;
        h = g;
        g = f;
        f = e;
        e = d + first;
        d = c;
        c = b;
        b = a;
        a = first + second;
    }
    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
    state[4] += e;
    state[5] += f;
    state[6] += g;
    state[7] += h;
}

static void bake_sha256_begin(BakeHash* hash)
{
    *hash = (BakeHash){
        .state = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 },
    };
}

// The bytes, whole blocks straight from them and the rest through the hash's block.
static void bake_sha256_bytes(BakeHash* hash, const void* bytes, size_t length)
{
    const uint8_t* from = bytes;
    size_t i = 0;
    while (i < length)
    {
        if (hash->length % 64 == 0 && length - i >= 64)
        {
            bake_sha256_block(hash->state, from + i);
            hash->length += 64;
            i += 64;
        }
        else
        {
            hash->block[hash->length % 64] = from[i];
            hash->length += 1;
            i += 1;
            if (hash->length % 64 == 0)
            {
                bake_sha256_block(hash->state, hash->block);
            }
        }
    }
}

static BakeKey bake_sha256_end(BakeHash* hash)
{
    const uint64_t bits = hash->length * 8;
    const uint8_t one = 0x80;
    const uint8_t zero = 0;
    bake_sha256_bytes(hash, &one, 1);
    while (hash->length % 64 != 56)
    {
        bake_sha256_bytes(hash, &zero, 1);
    }
    uint8_t length[8];
    for (uint32_t i = 0; i < 8; i += 1)
    {
        length[i] = (uint8_t)(bits >> (56 - 8 * i));
    }
    bake_sha256_bytes(hash, length, sizeof(length));
    BakeKey key;
    for (uint32_t i = 0; i < 8; i += 1)
    {
        key.bytes[4 * i] = (uint8_t)(hash->state[i] >> 24);
        key.bytes[4 * i + 1] = (uint8_t)(hash->state[i] >> 16);
        key.bytes[4 * i + 2] = (uint8_t)(hash->state[i] >> 8);
        key.bytes[4 * i + 3] = (uint8_t)hash->state[i];
    }
    return key;
}

static BakeKey bake_build_id_hash(const BakeImage* image)
{
    BakeHash hash;
    bake_sha256_begin(&hash);
    bake_sha256_bytes(&hash, image->bytes, (size_t)image->length);
    return bake_sha256_end(&hash);
}

// Replaces the build ID with one derived from the baked file, with the note's descriptor zeroed for the hash. No link
// with a build ID note leaves it as it is.
static bool bake_build_id_write(BakeImage* image)
{
    BakeBuildId build_id;
    bool result = bake_find_build_id(image, &build_id);
    if (result && build_id.bytes != NULL && build_id.length != 0)
    {
        memset(build_id.bytes, 0, build_id.length);
        const BakeKey key = bake_build_id_hash(image);
        for (uint64_t i = 0; i < build_id.length; i += 1)
        {
            build_id.bytes[i] = key.bytes[i % sizeof(key.bytes)];
        }
    }
    return result;
}

// Whether the file's build ID is the one bake_build_id_write gives it.
static bool bake_build_id_current(const BakeImage* image)
{
    BakeBuildId build_id;
    bool result = bake_find_build_id(image, &build_id);
    if (result && build_id.bytes != NULL && build_id.length != 0)
    {
        uint8_t* saved = malloc(build_id.length);
        result = saved != NULL;
        if (result)
        {
            memcpy(saved, build_id.bytes, build_id.length);
            memset(build_id.bytes, 0, build_id.length);
            const BakeKey key = bake_build_id_hash(image);
            for (uint64_t i = 0; i < build_id.length; i += 1)
            {
                result &= saved[i] == key.bytes[i % sizeof(key.bytes)];
            }
            memcpy(build_id.bytes, saved, build_id.length);
            free(saved);
        }
    }
    return result;
}

// A fresh instrumented process must observe the published table bytes and reproduce them at a different load address.
// A host that fixes both mappings can still use the ordinary cold PIE.
static int bake_verify_pie(const char* path)
{
    char address[2 + 2 * sizeof(uintptr_t) + 1];
    snprintf(address, sizeof(address), "%p", (void*)__start_buster_baked);
    char* arguments[] = { (char*)path, "test-baked-tables", "--verify-pie", address, NULL };
    pid_t child;
    int result = 1;
    if (posix_spawn(&child, path, NULL, NULL, arguments, environ) != 0)
    {
        fprintf(stderr, "bake-tables: couldn't start the PIE verifier\n");
    }
    else
    {
        int status;
        pid_t waited;
        do
        {
            waited = waitpid(child, &status, 0);
        }
        while (waited < 0 && errno == EINTR);
        result = waited == child && WIFEXITED(status) ? WEXITSTATUS(status) : 1;
    }
    return result;
}

static int run_bake_command(int argc, char** argv)
{
    BakeImage image;
    memset(&image, 0, sizeof(image));
    const bool stage = argc == 3 && strcmp(argv[2], "--stage-pie") == 0;
    const bool valid = argc == 2 || stage;
    int result = valid ? bake_read_image(&image) : 1;
    if (!valid)
    {
        fprintf(stderr, "usage: compiler bake-tables OUTPUT [--stage-pie]\n");
    }
    else if (result == BUSTER_BAKE_SKIPPED)
    {
        fprintf(stderr, "bake-tables: this executable has no buster_baked section\n");
    }
    else if (result == 0 && image.position_independent && !BUSTER_BAKE_PIE)
    {
        fprintf(stderr, "bake-tables: a position-independent executable builds its tables when it runs\n");
        result = BUSTER_BAKE_SKIPPED;
    }
    result = result == 0 && !bake_build(&image) ? 1 : result;
    if (result == 0)
    {
        memcpy(image.bytes + image.section_offset, __start_buster_baked, bake_section_size());
        bake_seal(&image);
        if (!bake_build_id_write(&image))
        {
            fprintf(stderr, "bake-tables: can't update the build ID\n");
            result = 1;
        }
        else if (!bake_write(argv[1], image.bytes, image.length, 0755))
        {
            fprintf(stderr, "bake-tables: can't write %s\n", argv[1]);
            result = 1;
        }
    }
    if (result == 0 && image.position_independent)
    {
        // The build driver owns the unpublished partial file. Give it the address from this instrumented run so
        // it can start the verifier independently, including when the sanitizer relaunched this process.
        if (stage)
        {
            printf("%p\n", (void*)__start_buster_baked);
            result = BUSTER_BAKE_VERIFY_STAGED_PIE;
        }
        else
        {
            result = bake_verify_pie(argv[1]);
            if (result != 0)
            {
                unlink(argv[1]);
            }
        }
    }
    if (image.bytes)
    {
        munmap(image.bytes, image.length);
    }
    return result;
}

static int run_baked_tables_test(int argc, char** argv)
{
    const bool verify_pie = argc == 3 && strcmp(argv[1], "--verify-pie") == 0;
    BakeImage image;
    memset(&image, 0, sizeof(image));
    int result = argc == 1 || verify_pie ? bake_read_image(&image) : 1;
    if (result == BUSTER_BAKE_SKIPPED)
    {
        fprintf(stderr, "test-baked-tables: this executable has no buster_baked section\n");
        result = 1;
    }
    if (result == 0 && verify_pie)
    {
        char address[2 + 2 * sizeof(uintptr_t) + 1];
        snprintf(address, sizeof(address), "%p", (void*)__start_buster_baked);
        if (!image.position_independent || memcmp(__start_buster_baked, image.bytes + image.section_offset, bake_section_size()) != 0)
        {
            fprintf(stderr, "test-baked-tables: PIE loader changed the published table bytes\n");
            result = 1;
        }
        else if (strcmp(address, argv[2]) == 0)
        {
            fprintf(stderr, "test-baked-tables: the verifier mapped at the baker's address\n");
            result = BUSTER_BAKE_SKIPPED;
        }
    }
    // Whether this executable started with any table built: then its file must be a fresh build's, and a complete bake
    // has every initializer's state. A file that starts with none is the unbaked path (BUSTER_BAKE=0, or a link
    // without build.sh), which builds the tables when it runs.
    const bool initialized = result == 0 && x86_encoder_initialized;
    const bool complete = initialized;
    uint8_t* first = result == 0 ? malloc(bake_section_size()) : NULL;
    if (argc != 1 && !verify_pie)
    {
        fprintf(stderr, "usage: compiler test-baked-tables\n");
    }
    else if (result == 0 && !first)
    {
        fprintf(stderr, "test-baked-tables: out of memory\n");
        result = 1;
    }
    if (result == 0)
    {
        const bool built_once = bake_build(&image);
        memcpy(first, __start_buster_baked, bake_section_size());
        const bool built_twice = built_once && bake_build(&image);
        const bool same = built_twice && memcmp(first, __start_buster_baked, bake_section_size()) == 0;
        const bool current = !initialized || memcmp(image.bytes + image.section_offset, first, bake_section_size()) == 0;
        const bool build_id = !initialized || bake_build_id_current(&image);
        const char* state = complete ? (current ? "baked, the same as built" : "BAKED, BUT NOT AS BUILT")
                                     : initialized ? (current ? "partially initialized, the same as built" : "PARTIALLY INITIALIZED, NOT AS BUILT")
                                                   : "not baked (built when it runs)";
        printf("baked tables: %llu bytes, %s; built twice, %s; nothing written outside them: %s; build ID: %s\n",
               (unsigned long long)bake_section_size(), state, same ? "the same bytes" : "DIFFERENT BYTES",
               BUSTER_BAKE_RUNTIME_STATE ? "not checked (the sanitizer runtime's state)" : built_twice ? "yes" : "NO",
               !initialized ? "not checked" : build_id ? "current" : "STALE");
        result = built_twice && same && current && build_id && (!verify_pie || complete) ? 0 : 1;
    }
    free(first);
    if (image.bytes)
    {
        munmap(image.bytes, image.length);
    }
    return result;
}
