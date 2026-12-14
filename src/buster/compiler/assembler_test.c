// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Independent fixtures, GNU as object comparison, executable behavior, and malformed-input tests.

typedef struct AsmTest AsmTest;
struct AsmTest
{
    X86MatchIndex* index;
    X86Architecture architecture;
    Arena scalar;
    Arena vector;
    uint64_t checks;
    uint64_t failures;
    // The vector path's outputs, folded in order (FNV-1a) while `digesting`: the in-process checks before the file and
    // GNU as checks, on every target but the host's own. With the default seed and fuzz count they must give
    // BUSTER_ASM_TEST_DIGEST, recorded where the scalar paths gave the same outputs (#2924; re-recorded for
    // forward-constant folding, #5042).
    uint64_t digest;
    bool digesting;
};

#define BUSTER_ASM_TEST_DIGEST 0x8e8d82ffb669ea0bull

static void asm_test_fold(AsmTest* test, const void* bytes, uint64_t size)
{
    if (test->digesting)
    {
        const uint8_t* at = bytes;
        for (uint64_t i = 0; i < size; i += 1)
        {
            test->digest = (test->digest ^ at[i]) * 0x100000001b3ull;
        }
    }
}

static void asm_test_fold_u64(AsmTest* test, uint64_t value)
{
    asm_test_fold(test, &value, sizeof(value));
}

// A diagnostic's text with its terminator, or nothing for none, so that no error and an empty one differ.
static void asm_test_fold_text(AsmTest* test, const char* text)
{
    const uint64_t length = text != 0 ? strlen(text) + 1 : 0;
    asm_test_fold_u64(test, length);
    asm_test_fold(test, text, length);
}

static void asm_test_check(AsmTest* test, bool accepted, const char* name, const char* detail)
{
    test->checks += 1;
    if (!accepted)
    {
        if (test->failures < 16)
        {
            fprintf(stderr, "assembler: %s: %s\n", name, detail != 0 ? detail : "failed");
        }
        test->failures += 1;
    }
}

// Only the external oracle/tool is cached. The assembler paths and generated executables still run on every test.
static int asm_test_tool(char* const* arguments, const char* artifact, const char* output, const char* errors)
{
    const char* files[] = { artifact };
    OracleRun run = {
        .purpose = "assembler independent tool oracle",
        .arguments = arguments,
        .files = files,
        .file_count = artifact != 0,
        .dependencies = true,
        .timeout = BUSTER_OBJECT_TEST_RUN_SECONDS,
    };
    return oracle_test_run(&run, output, errors, 0, 0);
}

static AsmResult asm_test_pair(AsmTest* test, String8 source, int expected, X86Architecture architecture)
{
    if (test->architecture != architecture)
    {
        static const char* const names[] = {"x86-64", "x86-64-v2", "x86-64-v3", "x86-64-v4", "znver5", "native"};
        X86Target target;
        const bool parsed = x86_target_parse(names[architecture], strlen(names[architecture]), &target);
        asm_test_check(test, parsed, "target configuration", 0);
        x86_match_initialize(test->index, &target);
        test->architecture = architecture;
    }
    test->scalar.length = 0;
    test->vector.length = 0;
    AsmParser lex_vector =
        {
            .source = source,
            .tokens = BUSTER_ARENA_PUSH_ARRAY(&test->vector, AsmToken, source.length + 4),
    };
    if (lex_vector.tokens != 0)
    {
        asm_lex_vector(&lex_vector);
        if (architecture != X86_ARCH_NATIVE)
        {
            asm_test_fold_u64(test, lex_vector.token_count);
            asm_test_fold(test, lex_vector.tokens, (lex_vector.token_count + 1) * sizeof(AsmToken));
        }
    }
    else
    {
        asm_test_check(test, false, "token allocation", 0);
    }
    test->scalar.length = 0;
    test->vector.length = 0;
    AsmResult vector = asm_assemble(source, test->index, (AsmOptions){0}, &test->vector);
    if (expected >= 0)
    {
        asm_test_check(test, (vector.error == 0) == (expected != 0), "fixture acceptance", vector.error);
        if ((vector.error == 0) != (expected != 0))
        {
            fprintf(stderr, "source: %.*s\nlocation: %u\n", (int)source.length, source.pointer, vector.location);
        }
    }
    const bool folded = architecture != X86_ARCH_NATIVE;
    if (folded)
    {
        asm_test_fold_text(test, vector.error);
        asm_test_fold_u64(test, vector.location);
        asm_test_fold_u64(test, vector.error_name.length);
        asm_test_fold(test, vector.error_name.pointer, vector.error_name.length);
    }
    if (vector.error == 0)
    {
        const Object b = asm_object(&vector, BUSTER_S8("fixture.s"), &test->vector);
        asm_test_check(test, b.error == OBJECT_ERROR_NONE, "fixture ELF", "object writer failed");
        if (folded)
        {
            asm_test_fold_u64(test, b.error);
            asm_test_fold_u64(test, b.size);
            asm_test_fold(test, b.bytes, b.size);
        }
    }
    return vector;
}

static const char asm_test_function[] =
    ".intel_syntax noprefix\n"
    ".text\n.globl assembly_sum\n.type assembly_sum,@function\n"
    "assembly_sum:\n"
    "push rbp\nmov rbp, rsp\n"
    "xor eax, eax\nxor ecx, ecx\njmp check\n"
    "again:\nadd rax, qword ptr [rdi+rcx*8]\ninc rcx\n"
    "check:\ncmp rcx, rsi\njb again\n"
    "add rax, 200\nmov rdi, rax\ncall external_twice\n"
    "add rax, qword ptr [rip+bias]\npop rbp\nret\n"
    ".size assembly_sum, .-assembly_sum\n"
    ".section .rodata\n.balign 8\n.type bias,@object\n"
    "bias: .quad 3\n.size bias, 8\n";

// High bases or XMM registers make both movq encodings equally long; segment offsets must not hide their row. SS's
// override too (#1447), with clang's 36.
static const char asm_test_segmented_movq[] =
    "segmented_movq:\n"
    "movq %fs:(%r8),%xmm0\nmovq %gs:(%r8),%xmm0\n"
    "movq %fs:(%rax),%xmm8\nmovq %gs:(%rax),%xmm8\n"
    "movq %xmm0,%fs:(%r8)\nmovq %xmm0,%gs:(%r8)\n"
    "movq %xmm8,%fs:(%rax)\nmovq %xmm8,%gs:(%rax)\n"
    "movq %ss:(%r8),%xmm0\nmovq %xmm8,%ss:(%rax)\n"
    "movl %ss:4(%rdi),%eax\nmovb %al,%ss:(%rsi)\n";

// 32-bit addresses in 64-bit mode (#2339), as GNU as and clang's integrated assembler take them: 32-bit bases and
// indexes (r8d to r15d too), EIP, a VSIB with a 32-bit base, and their 67 after a waiting form's 9B and a segment
// override but before 66, lock and VEX; an absolute disp32 of a 32-bit address is GNU as's R_X86_64_32. Both syntaxes.
static const char asm_test_address32[] =
    "address32:\n"
    "leal (%eax,%ecx), %eax\nlock addl $1,(%eax)\nmovw %ax,%fs:(%eax)\nfstcw (%eax)\nvmovdqu (%r8d),%ymm0\n"
    "movl %fs:4(%eax,%r9d,4),%eax\nlock xaddw %ax,%gs:(%ecx)\nmovl x(%eip), %eax\nmovl 8(%esp), %eax\nmovl (%ebp), %eax\n"
    "vpgatherdd %xmm2,(%eax,%xmm1,4),%xmm0\nmovl x(,%eax,8), %ecx\njmp *(%eax)\ncallq *8(%r15d)\nmovl 0x10, %eax\n"
    ".intel_syntax noprefix\nlea eax, [eax+ecx]\nmov eax, dword ptr [eip+x]\nmov ecx, [r9d+4*eax+8]\nmov eax, [ebx]\n.att_syntax prefix\n";

// MMX's registers in both syntaxes and either case (#1846): movq's and movd's forms, the load's and the store's, and the
// MMX instructions the target table already had (emms, pxor, paddd).
static const char asm_test_mmx[] =
    "mmx:\n"
    "movq %mm0,%rax\nmovq %rax,%mm1\nmovq (%rdi),%mm2\nmovq %mm3,(%rdi)\nmovq %mm4,%mm5\nmovd %mm0,%eax\nmovd (%rsi),%mm6\n"
    "movd %mm7,4(%rsp)\nmovd %r9d,%mm3\nmovq %r10,%mm7\nmovq %MM2,%rcx\nemms\npxor %mm1,%mm1\npaddd (%rax),%mm2\n"
    ".intel_syntax noprefix\nmovq mm1, rax\nmovq qword ptr [rdi+8], mm3\nmovq mm5, mm4\n.att_syntax prefix\n";

static const char asm_test_rep_scans[] =
    ".text\nscans:\n"
    "rep bsfw %cx,%ax\nrepz bsfl %ecx,%eax\nrep; bsfq %r9,%r8\n"
    "rep bsrw %cx,%ax\nrepe bsrl %ecx,%eax\nrep; bsrq %r9,%r8\n"
    "rep bsfl %fs:8(%rax),%ecx\nrep bsrq target(%rip),%rax\n"
    ".intel_syntax noprefix\nrep bsf ax,cx\nrep bsf eax,ecx\nrep bsf r8,r9\n"
    "rep bsr ax,cx\nrep bsr eax,ecx\nrep bsr r8,r9\n.att_syntax prefix\n"
    "jmp 1f\n.zero 123\nrep bsfl %ecx,%eax\n1:\n"
    "jmp 2f\n.zero 124\nrep bsfl %ecx,%eax\n2:\n"
    "3:\n.zero 122\nrep bsfl %ecx,%eax\njmp 3b\n"
    "4:\n.zero 123\nrep bsfl %ecx,%eax\njmp 4b\n";

// Every mask move's five operand forms, in both syntaxes. Include k0, k7, extended GPRs, SIB addresses and the
// exact displacement main.c's naked semantics harness uses. GNU as supplies the independent encoding oracle.
static const char asm_test_kmov[] =
    ".intel_syntax noprefix\nmask_moves:\n"
    "kmovb k0,k7\nkmovb k1,byte ptr [r12+r9*4-129]\nkmovb byte ptr [r13],k2\nkmovb k3,r8d\nkmovb r9d,k4\n"
    "kmovw k5,k6\nkmovw k7,word ptr [rdi+2]\nkmovw word ptr [rsp+8],k0\nkmovw k1,eax\nkmovw r15d,k2\n"
    "kmovd k3,k4\nkmovd k5,dword ptr [rdi+4]\nkmovd dword ptr [r12],k6\nkmovd k7,r10d\nkmovd eax,k0\n"
    "kmovq k1,k2\nkmovq k0,qword ptr [rdi+2240]\nkmovq qword ptr [rdi+2240],k0\nkmovq k3,r11\nkmovq r14,k7\n"
    ".att_syntax prefix\n"
    "kmovb %k7,%k0\nkmovb -129(%r12,%r9,4),%k1\nkmovb %k2,(%r13)\nkmovb %r8d,%k3\nkmovb %k4,%r9d\n"
    "kmovw %k6,%k5\nkmovw 2(%rdi),%k7\nkmovw %k0,8(%rsp)\nkmovw %eax,%k1\nkmovw %k2,%r15d\n"
    "kmovd %k4,%k3\nkmovd 4(%rdi),%k5\nkmovd %k6,(%r12)\nkmovd %r10d,%k7\nkmovd %k0,%eax\n"
    "kmovq %k2,%k1\nkmovq 2240(%rdi),%k0\nkmovq %k0,2240(%rdi)\nkmovq %r11,%k3\nkmovq %k7,%r14\n";

// A copy of `count` relocation entries at `records` in offset order, stably: each entry's key, its offset above its
// index, built 8 at a time, then sorted (import_sort_keys), and the entries copied in the keys' order. 0 if an offset
// is past UINT32_MAX, which no fixup has, or the arena has no room.
static const char* assembler_test_sort_relocations(const char* records, uint64_t count, Arena* arena)
{
    uint64_t* keys = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, 2 * count);
    char* sorted = BUSTER_ARENA_PUSH_ARRAY(arena, char, count * sizeof(Elf64_Rela));
    const __m512i lane_index = _mm512_set_epi64(7, 6, 5, 4, 3, 2, 1, 0);
    __m512i largest = _mm512_setzero_si512();
    for (uint64_t first = 0; keys != 0 && first < count; first += BUSTER_IMPORT_BATCH)
    {
        const uint32_t n = (uint32_t)(count - first < BUSTER_IMPORT_BATCH ? count - first : BUSTER_IMPORT_BATCH);
        __m512i words[3];
        import_load_records3(records + first * sizeof(Elf64_Rela), n, words);
        largest = _mm512_mask_max_epu64(largest, (__mmask8)import_lane_mask(n), largest, words[0]);
        import_store64(keys + first, _mm512_or_si512(_mm512_slli_epi64(words[0], 32), _mm512_add_epi64(lane_index, _mm512_set1_epi64((long long)first))), n);
    }
    const uint64_t offset_limit = _mm512_reduce_max_epu64(largest);
    const char* result = keys != 0 && sorted != 0 && offset_limit <= UINT32_MAX ? sorted : 0;
    const uint64_t* order = result != 0 ? import_sort_keys(keys, count, offset_limit) : 0;
    for (uint64_t e = 0; result != 0 && e < count; e += 1)
    {
        memcpy(sorted + e * sizeof(Elf64_Rela), records + (order[e] & BUSTER_IMPORT_LOW32) * sizeof(Elf64_Rela), sizeof(Elf64_Rela));
    }
    return result;
}

static bool asm_test_ordered_object(ObjectView* view, String8 bytes, bool foreign, Arena* scratch, char* error, uint64_t error_size)
{
    // GAS appends relaxed branch relocations after ones made during parsing. ELF permits that order; the shared
    // comparator expects offset order. The native DWARF writer groups .debug_info relocations by target kind.
    // For a native object normalize only that section, preserving the order checks on instructions and data.
    ImportElf elf;
    bool valid = import_elf(&elf, bytes, ET_REL).error == IMPORT_ERROR_NONE;
    for (uint32_t index = 1; valid && index < elf.section_count; index += 1)
    {
        const Elf64_Shdr header = import_section_header(&elf, index);
        String8 name;
        if (header.sh_type == SHT_RELA && (foreign || (import_section_name(&elf, &header, &name) && import_equal(name, ".rela.debug_info"))))
        {
            uint64_t count = 0;
            valid = import_table(&header, sizeof(Elf64_Rela), &count) && count <= UINT32_MAX && import_within(bytes.length, header.sh_offset, header.sh_size);
            if (valid && count > 1)
            {
                const uint64_t saved = scratch->length;
                const char* sorted = assembler_test_sort_relocations(bytes.pointer + header.sh_offset, count, scratch);
                valid = sorted != 0;
                if (valid)
                {
                    memcpy(bytes.pointer + header.sh_offset, sorted, header.sh_size);
                }
                arena_pop_to(scratch, saved);
            }
        }
    }
    if (!valid)
    {
        snprintf(error, error_size, "cannot normalize relocation order");
    }
    return valid && object_view_open(view, (const uint8_t*)bytes.pointer, bytes.length, foreign, error, error_size);
}

static bool asm_test_gnu_object(ObjectView* view, String8 bytes, Arena* scratch, char* error, uint64_t error_size)
{
    return asm_test_ordered_object(view, bytes, true, scratch, error, error_size);
}

static bool asm_test_oracle(AsmTest* test, const char* source, const char* directory, X86Architecture architecture)
{
    const String8 text = {.pointer = (char*)source, .length = strlen(source)};
    AsmResult result = asm_test_pair(test, text, 1, architecture);
    bool passed = result.error == 0;
    char assembly[PATH_MAX];
    char theirs_path[PATH_MAX];
    char output[PATH_MAX];
    char errors[PATH_MAX];
    // A stable fixture identity gives each source its own key instead of churning the cache's 32 variants of oracle.s.
    snprintf(assembly, sizeof(assembly), "%s/oracle-%016llx.s", directory, (unsigned long long)test->checks);
    snprintf(theirs_path, sizeof(theirs_path), "%s/oracle.o", directory);
    snprintf(output, sizeof(output), "%s/output", directory);
    snprintf(errors, sizeof(errors), "%s/errors", directory);
    if (passed)
    {
        // The shared writer always emits the non-executable-stack marker. Ask GNU as for the same metadata.
        const size_t capacity = strlen(source) + 64;
        char* oracle_source = arena_push(&test->scalar, capacity, 1);
        const int length = oracle_source != 0 ? snprintf(oracle_source, capacity, "%s\n.section .note.GNU-stack,\"\",@progbits\n", source) : -1;
        unlink(theirs_path);
        passed = length > 0 && object_write_file(assembly, (const uint8_t*)oracle_source, length) == OBJECT_ERROR_NONE && oracle_epoch_file(assembly);
        // Uncompressed debug sections, which some binutils builds compress by default (#1115's line tables).
        char* arguments[] = {"as", "--64", "--nocompress-debug-sections", "-o", theirs_path, assembly, 0};
        passed = passed && asm_test_tool(arguments, theirs_path, output, errors) == 0;
    }
    if (passed)
    {
        const Object object = asm_object(&result, BUSTER_S8("fixture.s"), &test->vector);
        const String8 theirs_bytes = object_test_read_file(&test->vector, theirs_path);
        ObjectView ours;
        ObjectView theirs;
        char error[256] = {0};
        passed = object.error == OBJECT_ERROR_NONE && object_view_open(&ours, object.bytes, object.size, false, error, sizeof(error)) && asm_test_gnu_object(&theirs, theirs_bytes, &test->vector, error, sizeof(error));
        passed = passed && object_test_same_as(&ours, &theirs, error, sizeof(error));
        asm_test_check(test, passed, "GNU as sections/symbols/relocations", error);
    }
    else
    {
        asm_test_check(test, false, "GNU as fixture", result.error);
    }
    unlink(assembly);
    return passed;
}

static void asm_test_execution(AsmTest* test, const char* directory)
{
    AsmResult result = asm_test_pair(test, (String8){.pointer = (char*)asm_test_function, .length = sizeof(asm_test_function) - 1}, 1, 0);
    if (result.error == 0)
    {
        char object_path[PATH_MAX];
        char c_path[PATH_MAX];
        char caller_path[PATH_MAX];
        char executable[PATH_MAX];
        char output[PATH_MAX];
        char errors[PATH_MAX];
        snprintf(object_path, sizeof(object_path), "%s/function.o", directory);
        snprintf(c_path, sizeof(c_path), "%s/caller.c", directory);
        snprintf(caller_path, sizeof(caller_path), "%s/caller.o", directory);
        snprintf(executable, sizeof(executable), "%s/program", directory);
        snprintf(output, sizeof(output), "%s/output", directory);
        snprintf(errors, sizeof(errors), "%s/errors", directory);
        const Object object = asm_object(&result, BUSTER_S8("function.s"), &test->vector);
        static const char caller[] =
            "extern long assembly_sum(const long*, long);\n"
            "long external_twice(long value) { return value * 2; }\n"
            "int main(void) { const long values[] = {1, 2, 3, 4}; return assembly_sum(values, 4) == 423 && assembly_sum(values, 0) == 403 ? 0 : 1; }\n";
        bool okay = object.error == OBJECT_ERROR_NONE && object_write_file(object_path, object.bytes, object.size) == OBJECT_ERROR_NONE && object_write_file(c_path, (const uint8_t*)caller, sizeof(caller) - 1) == OBJECT_ERROR_NONE;
        char* compile[] = {"clang", "-c", c_path, "-o", caller_path, 0};
        char* link[] = {"clang", caller_path, object_path, "-o", executable, 0};
        char* run[] = {executable, 0};
        okay = okay && asm_test_tool(compile, caller_path, output, errors) == 0 && object_test_run(link, output, errors) == 0 && object_test_run(run, output, errors) == 0;
        unlink(caller_path);
        asm_test_check(test, okay, "link and execute external call/data fixture", 0);
    }
    static const char self_contained[] =
        ".intel_syntax noprefix\n.globl _start\n_start:\n"
        "mov edi, 0\nmov eax, 60\nsyscall\n";
    result = asm_test_pair(test, (String8){.pointer = (char*)self_contained, .length = sizeof(self_contained) - 1}, 1, 0);
    if (result.error == 0)
    {
        const Object object = asm_object(&result, BUSTER_S8("start.s"), &test->vector);
        const String8 file = {.pointer = (char*)object.bytes, .length = object.size};
        LinkCapacity capacity = {0};
        Link imported;
        ImportObject imported_object;
        bool okay = import_object_capacity(file, &capacity).error == IMPORT_ERROR_NONE && link_initialize(&imported, &test->scalar, &test->scalar, capacity);
        okay = okay && import_object(&imported, file, 0, BUSTER_LINK_SOURCE_FOREIGN_OBJECT, &test->scalar, &imported_object).error == IMPORT_ERROR_NONE;
        SymbolId entry = 0;
        for (SymbolId i = 1; okay && i < imported.symbols.count; i += 1)
        {
            const NameId name = imported.symbols.name[i];
            if (imported.names.length[name] == 6 && memcmp(imported.names.bytes[name], "_start", 6) == 0)
            {
                entry = i;
            }
        }
        char path[PATH_MAX];
        snprintf(path, sizeof(path), "%s/direct", directory);
        ExecutableResult built;
        okay = okay && entry != 0 && executable_test_write(&imported, entry, (String8){.pointer = path, .length = strlen(path)}, 1, &built, 0, 0);
        uint8_t output[256];
        uint64_t length = 0;
        int status = -1;
        okay = okay && executable_test_run(path, output, &length, &status) && status == 0;
        asm_test_check(test, okay, "shared importer and linker consume assembler ELF", 0);
    }
}

static void asm_test_driver(AsmTest* test, const char* directory)
{
    char input[PATH_MAX];
    char preprocessed[PATH_MAX];
    char object[PATH_MAX];
    char c_object[PATH_MAX];
    char output[PATH_MAX];
    char errors[PATH_MAX];
    snprintf(input, sizeof(input), "%s/driver.s", directory);
    snprintf(preprocessed, sizeof(preprocessed), "%s/driver.S", directory);
    snprintf(object, sizeof(object), "%s/driver.o", directory);
    snprintf(c_object, sizeof(c_object), "%s/driver-c.o", directory);
    snprintf(output, sizeof(output), "%s/output", directory);
    snprintf(errors, sizeof(errors), "%s/errors", directory);
    bool okay = object_write_file(input, (const uint8_t*)asm_test_function, sizeof(asm_test_function) - 1) == OBJECT_ERROR_NONE;
    char* vector[] = { "/proc/self/exe", "assemble", "-o", object, input, 0 };
    char* compile[] = { "/proc/self/exe", "-c", "-o", c_object, input, 0 };
    okay = okay && object_test_run(vector, output, errors) == 0 && object_test_run(compile, output, errors) == 0;
    const uint64_t saved = test->scalar.length;
    const String8 a = object_test_read_file(&test->scalar, object);
    const String8 b = object_test_read_file(&test->scalar, c_object);
    okay = okay && a.length != 0 && a.length == b.length && memcmp(a.pointer, b.pointer, a.length) == 0;
    asm_test_check(test, okay, "driver assemble and -c give the same object", 0);
    char* unsupported[] = {"/proc/self/exe", "assemble", "-m32", "-o", object, input, 0};
    asm_test_check(test, object_test_run(unsupported, output, errors) == 1, "unsupported output-mode flag is rejected", 0);
    static const char invalid[] = ".intel_syntax noprefix\nadd rax,0x80000000\n";
    okay = object_write_file(input, (const uint8_t*)invalid, sizeof(invalid) - 1) == OBJECT_ERROR_NONE;
    okay = okay && object_test_run(vector, output, errors) == 1;
    const String8 diagnostic = object_test_read_file(&test->scalar, errors);
    const String8 kept = object_test_read_file(&test->scalar, object);
    bool located = false;
    for (uint64_t at = 0; at + 12 <= diagnostic.length; at += 1)
    {
        located |= memcmp(diagnostic.pointer + at, ":2:1: error:", 12) == 0;
    }
    okay = okay && located;
    okay = okay && kept.length == a.length && memcmp(kept.pointer, a.pointer, a.length) == 0;
    asm_test_check(test, okay, "source diagnostic and existing output preserved on failure", 0);
    okay = object_write_file(preprocessed, (const uint8_t*)asm_test_function, sizeof(asm_test_function) - 1) == OBJECT_ERROR_NONE;
    vector[4] = preprocessed;
    okay = okay && object_test_run(vector, output, errors) == 0;
    const String8 cpp = object_test_read_file(&test->scalar, object);
    // The file symbol names the actual .S input; compare the object contents through the ELF view below instead.
    ObjectView original;
    ObjectView preprocessor;
    char difference[256] = {0};
    okay = okay && object_view_open(&original, (const uint8_t*)a.pointer, a.length, false, difference, sizeof(difference)) && object_view_open(&preprocessor, (const uint8_t*)cpp.pointer, cpp.length, false, difference, sizeof(difference));
    okay = okay && object_test_same_as(&original, &preprocessor, difference, sizeof(difference));
    asm_test_check(test, okay, ".S through shared preprocessor", difference);
    test->scalar.length = saved;
}

static void asm_test_preprocessing(AsmTest* test, const char* directory)
{
    char input[PATH_MAX];
    char header[PATH_MAX];
    char object[PATH_MAX];
    char clang_source[PATH_MAX];
    char output[PATH_MAX];
    char errors[PATH_MAX];
    snprintf(input, sizeof(input), "%s/driver.S", directory);
    snprintf(header, sizeof(header), "%s/values.h", directory);
    snprintf(object, sizeof(object), "%s/driver.o", directory);
    snprintf(clang_source, sizeof(clang_source), "%s/preprocessed.s", directory);
    snprintf(output, sizeof(output), "%s/output", directory);
    snprintf(errors, sizeof(errors), "%s/errors", directory);
    static const char definitions[] =
        "#define VALUE 200\n#define IMM(x) $x\n#define CAT(a,b) a ## b\n#define STR(x) #x\n#define PASTE(x) $ ## x\n#define REG(x) % ## x\n"
        "#if !defined(__ASSEMBLER__) || defined(REMOVE) || OVERRIDE != 7\n#error assembly options\n#endif\n";
    static const char source[] =
        "#include <values.h>\n# ordinary assembly comment VALUE\n"
        ".text\n.globl cpp_function\n.type cpp_function,@function\ncpp_function:\n"
        "movl $VALUE, %eax # inline comment VALUE\naddl IMM(OVERRIDE), %eax\n"
        "addl $\\\nVALUE, %eax\nmovl PASTE(OVERRIDE), REG(ecx) # 1$e+5 cost\njmp 1f\n1: ret\n.size cpp_function, .-cpp_function\n"
        ".data\nCAT(data_,label): .quad external+5\n"
        ".ascii STR(VALUE), \"$VALUE # /* still a string */\"\n"
        ".intel_syntax noprefix\n.text\nmov eax, OVERRIDE\n.att_syntax prefix\nret\n";
    bool okay = object_write_file(header, (const uint8_t*)definitions, sizeof(definitions) - 1) == OBJECT_ERROR_NONE && object_write_file(input, (const uint8_t*)source, sizeof(source) - 1) == OBJECT_ERROR_NONE;
    char* vector[] = {"/proc/self/exe", "assemble", "-I", (char*)directory, "-DOVERRIDE=7", "-DREMOVE", "-UREMOVE", "-o", object, input, 0};
    char* clang[] = {"clang", "-E", "-P", "-x", "assembler-with-cpp", "-I", (char*)directory, "-DOVERRIDE=7", "-DREMOVE", "-UREMOVE", "-o", clang_source, input, 0};
    okay = okay && object_test_run(vector, output, errors) == 0 && asm_test_tool(clang, clang_source, output, errors) == 0;
    Arena files = arena_reserve(1ull << 28);
    const String8 a = object_test_read_file(&files, object);
    const String8 text = object_test_read_file(&files, clang_source);
    okay = okay && a.length != 0;
    asm_test_check(test, okay, ".S macros, includes, comments and output", 0);
    if (okay)
    {
        char* terminated = arena_push(&files, text.length + 1, 1);
        okay = terminated != 0;
        if (okay)
        {
            memcpy(terminated, text.pointer, text.length);
            terminated[text.length] = 0;
            // Independently preprocess with Clang, assemble with GNU as, then compare Buster's .S object with both.
            okay = asm_test_oracle(test, terminated, directory, 0);
            ObjectView ours;
            ObjectView oracle;
            char difference[256] = {0};
            char oracle_path[PATH_MAX];
            snprintf(oracle_path, sizeof(oracle_path), "%s/oracle.o", directory);
            const String8 oracle_bytes = object_test_read_file(&files, oracle_path);
            okay = okay && object_view_open(&ours, (const uint8_t*)a.pointer, a.length, false, difference, sizeof(difference)) && object_view_open(&oracle, (const uint8_t*)oracle_bytes.pointer, oracle_bytes.length, true, difference, sizeof(difference));
            okay = okay && object_test_same_as(&ours, &oracle, difference, sizeof(difference));
            asm_test_check(test, okay, ".S against Clang preprocessing and GNU as", difference);
        }
        asm_test_check(test, okay, ".S oracle allocation and comparison", 0);
    }
    static const char bad_header[] = "#line 73 \"assembly-source.h\"\nthis_is_not_an_instruction\n";
    static const char bad_source[] = "#include <values.h>\n";
    okay = object_write_file(header, (const uint8_t*)bad_header, sizeof(bad_header) - 1) == OBJECT_ERROR_NONE && object_write_file(input, (const uint8_t*)bad_source, sizeof(bad_source) - 1) == OBJECT_ERROR_NONE;
    okay = okay && object_test_run(vector, output, errors) == 1;
    const String8 diagnostic = object_test_read_file(&files, errors);
    const String8 kept = object_test_read_file(&files, object);
    static const char expected[] = "assembly-source.h:73:1: error:";
    bool located = false;
    for (uint64_t at = 0; at + sizeof(expected) - 1 <= diagnostic.length; at += 1)
    {
        located |= memcmp(diagnostic.pointer + at, expected, sizeof(expected) - 1) == 0;
    }
    okay = okay && located && kept.length == a.length && memcmp(kept.pointer, a.pointer, a.length) == 0;
    if (!okay)
    {
        fprintf(stderr, "preprocessed diagnostic: %.*s\n", (int)diagnostic.length, diagnostic.pointer);
    }
    asm_test_check(test, okay, ".S included #line diagnostic and existing output preserved", 0);
    arena_release(&files);
}

static uint64_t asm_test_random(uint64_t* state)
{
    *state ^= *state << 13;
    *state ^= *state >> 7;
    *state ^= *state << 17;
    return *state;
}

static void asm_test_register_words(AsmTest* test, const uint64_t* words, const uint64_t* lengths)
{
    uint64_t descriptions[8];
    _mm512_storeu_si512(descriptions, asm_word_registers_vector(_mm512_loadu_si512(words), _mm512_loadu_si512(lengths)));
    for (uint32_t i = 0; i < 8; i += 1)
    {
        X86Operand reference = {0};
        const bool found = asm_register((String8){.pointer = (char*)(words + i), .length = lengths[i]}, &reference);
        const uint32_t expected = found ? X86_OPERAND_REGISTER | reference.reg << 8 | reference.class << 16 | reference.width << 24 : 0;
        const bool cached = descriptions[i] & BUSTER_ASM_REGISTER_CACHED;
        asm_test_check(test, !cached || (descriptions[i] & ~BUSTER_ASM_REGISTER_CACHED) == expected, "packed register spelling agrees with independent scalar grammar", 0);
        asm_test_check(test, cached, "all bounded register spellings are classified", 0);
    }
}

static void asm_test_registers(AsmTest* test)
{
    uint64_t words[8];
    uint64_t lengths[8];
    // Every two-byte key, including every collision and non-ASCII byte; then every three-letter mixed-case key.
    for (uint32_t base = 0; base < 65536; base += 8)
    {
        for (uint32_t i = 0; i < 8; i += 1)
        {
            words[i] = base + i;
            lengths[i] = 2;
        }
        asm_test_register_words(test, words, lengths);
    }
    static const char letters[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ";
    for (uint32_t base = 0; base < 52 * 52 * 52; base += 8)
    {
        for (uint32_t i = 0; i < 8; i += 1)
        {
            const uint32_t value = base + i;
            words[i] = letters[value % 52] | letters[value / 52 % 52] << 8 | letters[value / (52 * 52) % 52] << 16;
            lengths[i] = 3;
        }
        asm_test_register_words(test, words, lengths);
    }
    static const char* const prefixes[] =
    {
        "r",
        "xmm",
        "ymm",
        "zmm",
        "k",
    };
    static const char* const suffixes[] =
    {
        "",
        "b",
        "w",
        "d",
        "q",
    };
    for (uint32_t prefix = 0; prefix < BUSTER_ARRAY_LENGTH(prefixes); prefix += 1)
    {
        for (uint32_t suffix = 0; suffix < BUSTER_ARRAY_LENGTH(suffixes); suffix += 1)
        {
            for (uint32_t digits = 1; digits <= 6; digits += 1)
            {
                for (uint32_t base = 0; base < 136; base += 8)
                {
                    for (uint32_t capitals = 0; capitals < 32; capitals += 1)
                    {
                        for (uint32_t i = 0; i < 8; i += 1)
                        {
                            char text[32];
                            const uint32_t length = snprintf(text, sizeof(text), "%s%0*u%s", prefixes[prefix], digits, base + i, suffixes[suffix]);
                            lengths[i] = length < 8 ? length : 8;
                            words[i] = 0;
                            for (uint32_t at = 0; at < length && at < 5; at += 1)
                            {
                                if ((capitals & (1u << at)) && text[at] >= 'a' && text[at] <= 'z')
                                {
                                    text[at] -= 'a' - 'A';
                                }
                            }
                            memcpy(words + i, text, lengths[i]);
                        }
                        asm_test_register_words(test, words, lengths);
                    }
                }
            }
        }
    }
    asm_test_pair(test, BUSTER_S8(".intel_syntax noprefix\n.quad r000000008,r000000000009,zmm000001,k000003\n"), 1, X86_ARCH_V4);
}

static void asm_test_register_diagnostics(AsmTest* test)
{
    // Exercise every RIP spelling and both operand positions before and after the 16-row batch boundary. A later
    // bad directive must not hide the earlier invalid operand; both paths must report that operand's exact byte.
    for (uint32_t leading = 0; leading <= 17; leading += 1)
    {
        for (uint32_t capitals = 0; capitals < 8; capitals += 1)
        {
            char name[] = "rip";
            for (uint32_t i = 0; i < 3; i += 1)
            {
                if (capitals & (1u << i))
                {
                    name[i] -= 'a' - 'A';
                }
            }
            for (uint32_t operand = 0; operand < 2; operand += 1)
            {
                for (uint32_t later_error = 0; later_error < 2; later_error += 1)
                {
                    char source[512];
                    uint32_t length = snprintf(source, sizeof(source), ".intel_syntax noprefix\n");
                    for (uint32_t row = 0; row < leading; row += 1)
                    {
                        length += snprintf(source + length, sizeof(source) - length, "mov rax,rbx\n");
                    }
                    const uint32_t location = length + (operand == 0 ? 4 : 8);
                    length += snprintf(source + length, sizeof(source) - length, "mov %s,%s\n%s", operand == 0 ? name : "rax", operand == 1 ? name : "rax", later_error ? ".bad\n" : "");
                    const AsmResult result = asm_test_pair(test, (String8){.pointer = source, .length = length}, 0, 0);
                    const bool correct = result.error != 0 && strcmp(result.error, "invalid register operand (AT&T indirect branches require '*')") == 0 && result.location == location;
                    asm_test_check(test, correct, "standalone RIP keeps its diagnostic before later source errors", result.error);
                }
            }
        }
    }
}

static void asm_test_numbers(AsmTest* test)
{
    uint64_t words[8];
    uint64_t lengths[8];
    uint64_t descriptions[8];
    uint64_t values[8];
    // Every possible byte in each digit position at every supported length. Include partial batches and verify
    // inactive stores, using the scalar number grammar as the oracle for each accepted decimal spelling.
    for (uint32_t length = 0; length <= 8; length += 1)
    {
        for (uint32_t position = 0; position < (length != 0 ? length : 1); position += 1)
        {
            for (uint32_t byte = 0; byte < 256; byte += 8)
            {
                for (uint32_t count = 0; count <= 8; count += 1)
                {
                    for (uint32_t i = 0; i < 8; i += 1)
                    {
                        words[i] = 0;
                        memset(words + i, '1', length);
                        ((uint8_t*)(words + i))[position] = byte + i;
                        lengths[i] = length;
                        descriptions[i] = 0;
                        values[i] = UINT64_MAX;
                    }
                    asm_simple_words_vector(words, lengths, count, descriptions, values);
                    for (uint32_t i = 0; i < 8; i += 1)
                    {
                        if (i < count)
                        {
                            const String8 text = {.pointer = (char*)(words + i), .length = length};
                            __int128 value = 0;
                            const bool decimal = length != 0 && !(length > 1 && text.pointer[0] == '0') && asm_number(text, &value);
                            const bool found = descriptions[i] == X86_OPERAND_IMMEDIATE;
                            asm_test_check(test, found == decimal && (!found || values[i] == value), "bounded decimal reduction agrees with scalar grammar", 0);
                        }
                        else
                        {
                            asm_test_check(test, descriptions[i] == 0 && values[i] == UINT64_MAX, "partial decimal batch leaves inactive stores untouched", 0);
                        }
                    }
                }
            }
        }
    }
}

static void asm_test_matcher(AsmTest* test, uint64_t* random)
{
    X86Target target;
    x86_target_parse("x86-64-v4", 9, &target);
    x86_match_initialize(test->index, &target);
    test->architecture = X86_ARCH_V4;
    static const __int128 values[] =
    {
        -129,
        -128,
        -1,
        0,
        1,
        127,
        128,
        255,
        256,
        32767,
        65535,
        INT32_MIN,
        INT32_MAX,
        UINT32_MAX,
        INT64_MIN,
        UINT64_MAX,
        (__int128)UINT64_MAX + 1,
        (__int128)INT64_MIN - 1,
        // The unsigned spellings of sign-extended patterns at each width, which #221's rule takes, and the values next
        // to them, which it doesn't; and one past 32 bits whose low 32 bits would fit.
        0xff80,
        0xff7f,
        0xffffff80,
        0xffffff7f,
        (__int128)UINT64_MAX - 127,
        (__int128)UINT64_MAX - 128,
        (__int128)UINT64_MAX - 0x7fffffff,
        (__int128)UINT64_MAX - 0x80000000ll,
        ((__int128)1 << 32) + 5,
    };
    uint32_t length_checks = 0;
    for (uint32_t f = 0; f < BUSTER_X86_FORM_LEGACY_MODES; f += 1)
    {
        const X86FormDescription* form = &x86_form_descriptions[f];
        uint8_t roles[4];
        const uint32_t count = x86_match_roles(form->syntax, roles);
        if (test->index->allowed[f] && x86_match_supported(form) && count <= 4)
        {
            const String8 name = {.pointer = (char*)form->mnemonic, .length = strlen(form->mnemonic)};
            const uint32_t bucket = x86_match_bucket(test->index, name);
            uint32_t occurrences = 0;
            for (uint32_t at = test->index->begin[bucket]; at < test->index->begin[bucket + 1]; at += 1)
            {
                occurrences += test->index->forms[at] == f;
            }
            asm_test_check(test, occurrences == 1, "exact mnemonic index contains every eligible form once", form->mnemonic);
            for (uint32_t variant = 0; variant < 64; variant += 1)
            {
                X86MatchRequest request = {.mnemonic = name, .count = count};
                request.width = variant % 4 == 0 ? x86_match_suffix_width(form) : 0;
                request.broadcast = variant % 3 == 0 && (form->evex & BUSTER_X86_EVEX_BROADCAST) ? (uint32_t)form->operand_bytes / form->disp8_scale : 0;
                request.rounding = variant % 11 == 0;
                request.decorations = variant % 7 == 0 ? variant & 0xff : 0;
                for (uint32_t i = 0; i < count; i += 1)
                {
                    X86Operand* operand = &request.operands[i];
                    const uint32_t role = roles[i];
                    const uint16_t descriptor = role == X86_MATCH_RM ? form->rm : role == X86_MATCH_REG || role == X86_MATCH_IS4 ? form->reg
                                              : role == X86_MATCH_XMM0                         ? BUSTER_X86_OPERAND_V
                                              : role == X86_MATCH_ST0                          ? BUSTER_X86_OPERAND_ST
                                                                                               : form->vvvv;
                    const uint64_t bits = asm_test_random(random);
                    operand->width = form->operand_bytes;
                    operand->value = values[(variant + i) % BUSTER_ARRAY_LENGTH(values)];
                    operand->symbolic = variant % 9 == 0;
                    if (role == X86_MATCH_IMM || role == X86_MATCH_REL || role == X86_MATCH_ONE)
                    {
                        operand->kind = X86_OPERAND_IMMEDIATE;
                    }
                    else if (role == X86_MATCH_RM && (descriptor & BUSTER_X86_OPERAND_MEMORY) && (variant & 1))
                    {
                        operand->kind = X86_OPERAND_MEMORY;
                        operand->width = variant % 3 == 0 ? 0 : form->operand_bytes;
                        operand->mode = BUSTER_X86_MODE_MEMORY | BUSTER_X86_MODE_BASE;
                        operand->base = bits & 31;
                        operand->segment = (bits >> 5) % 3;
                        if (variant & 2)
                        {
                            operand->mode |= BUSTER_X86_MODE_INDEX | ((bits >> 10) & 3);
                            operand->index = (bits >> 12) & 31;
                        }
                        if (variant % 5 == 0)
                        {
                            operand->mode = BUSTER_X86_MODE_MEMORY | BUSTER_X86_MODE_RIP;
                            operand->base = 0;
                            operand->index = 0;
                        }
                    }
                    else
                    {
                        operand->kind = X86_OPERAND_REGISTER;
                        operand->class = descriptor & BUSTER_X86_OPERAND_CLASS;
                        operand->reg = bits & 31;
                        if (role == X86_MATCH_ACC || role == X86_MATCH_CL || role == X86_MATCH_DX)
                        {
                            operand->class = role == X86_MATCH_CL ? BUSTER_X86_CLASS_GPR8 : role == X86_MATCH_DX ? BUSTER_X86_CLASS_GPR16 : form->operand_bytes == 1 ? BUSTER_X86_CLASS_GPR8 : form->operand_bytes == 2 ? BUSTER_X86_CLASS_GPR16 : form->operand_bytes == 4 ? BUSTER_X86_CLASS_GPR32 : BUSTER_X86_CLASS_GPR64;
                            operand->reg = role == X86_MATCH_CL ? 1 : role == X86_MATCH_DX ? 2 : 0;
                        }
                        // XMM0 written out, and every fourth variant another XMM register, which no form takes there; and
                        // the x87's st(0) beside an st(i) (#147), every fourth variant another st(i).
                        if (role == X86_MATCH_XMM0)
                        {
                            operand->reg = variant % 4 == 1 ? bits & 31 : 0;
                        }
                        if (role == X86_MATCH_ST0 || (role == X86_MATCH_RM && operand->class == BUSTER_X86_CLASS_ST))
                        {
                            operand->reg = role == X86_MATCH_ST0 && variant % 4 != 1 ? 0 : bits & 7;
                        }
                        if (role == X86_MATCH_ACC && variant % 2 == 0)
                        {
                            operand->class = variant / 2 % 16;
                        }
                        if (operand->class == BUSTER_X86_CLASS_GPR8 && variant % 3 == 0)
                        {
                            operand->reg = (bits & 3) + 4 + BUSTER_X86_REGISTER_HIGH_BYTE;
                        }
                    }
                }
                const X86Match match = x86_match(test->index, &request);
                asm_test_fold_u64(test, (uint64_t)match.found | (uint64_t)match.ambiguous << 1 | (uint64_t)match.length << 2);
                if (match.found)
                {
                    asm_test_fold(test, &match.instruction, sizeof(X86Instruction));
                    uint8_t checked[BUSTER_X86_ENCODER_CAPACITY(1)];
                    uint8_t direct[BUSTER_X86_ENCODER_CAPACITY(1)];
                    const int64_t checked_length = x86_validate(&match.instruction, 1) == 1 ? x86_encode(&match.instruction, 1, checked, sizeof(checked), 0, 0) : -1;
                    const uint32_t direct_length = encode_one(&match.instruction, direct, X86_ENCODER_MODE_64);
                    const bool identical = checked_length > 0 && checked_length == match.length && direct_length == match.length && direct_length <= BUSTER_X86_MAX_INSTRUCTION_BYTES && memcmp(checked, direct, direct_length) == 0;
                    asm_test_check(test, identical, "validated matcher length and bytes against the validated encoder", form->mnemonic);
                    length_checks += 1;
                }
            }
        }
    }
    asm_test_check(test, length_checks != 0, "catalogue matcher checked-length coverage", "supported forms");
}

static void asm_test_targets(AsmTest* test)
{
    // The syntax admits forms from the form table itself (#1134), and the target table, which fails closed, keeps out
    // those it doesn't classify: every form any target's index holds has explicit ISA metadata, with every feature.
    X86Target everything = { .features = (UINT64_C(1) << X86_FEATURE_COUNT) - 1, .architecture = X86_ARCH_OTHER };
    x86_match_initialize(test->index, &everything);
    test->architecture = X86_ARCH_OTHER;
    for (uint32_t i = 0; i < test->index->begin[BUSTER_X86_MATCH_BUCKETS]; i += 1)
    {
        const uint32_t f = test->index->forms[i];
        asm_test_check(test, x86_target_requirement(f) != 0 && x86_match_supported(&x86_form_descriptions[f]), "indexed form is admitted and has ISA metadata", x86_form_descriptions[f].mnemonic);
    }
    const X86Target native = x86_target_native();
    for (X86Architecture architecture = X86_ARCH_BASELINE; architecture <= X86_ARCH_NATIVE; architecture += 1)
    {
        const bool avx2 = architecture == X86_ARCH_NATIVE ? (native.features & BUSTER_X86_FEATURE(AVX2)) != 0 : architecture >= X86_ARCH_V3;
        const bool avx512 = architecture == X86_ARCH_NATIVE ? (native.features & BUSTER_X86_FEATURE(AVX512F)) != 0 : architecture >= X86_ARCH_V4;
        const uint64_t mask_features = BUSTER_X86_FEATURE(AVX512F) | BUSTER_X86_FEATURE(AVX512BW) | BUSTER_X86_FEATURE(AVX512DQ);
        const bool masks = architecture == X86_ARCH_NATIVE ? (native.features & mask_features) == mask_features : architecture >= X86_ARCH_V4;
        const bool rdtscp = architecture == X86_ARCH_NATIVE ? (native.features & BUSTER_X86_FEATURE(RDTSCP)) != 0 : architecture >= X86_ARCH_ZNVER5;
        asm_test_pair(test, BUSTER_S8(".intel_syntax noprefix\nmov rax,200\naddps xmm0,xmm1\nret\n"), 1, architecture);
        asm_test_pair(test, BUSTER_S8("pause\nlfence\nmfence\nsfence\nrdtsc\n"), 1, architecture);
        asm_test_pair(test, (String8){.pointer = (char*)asm_test_rep_scans, .length = sizeof(asm_test_rep_scans) - 1}, 1, architecture);
        if (architecture == X86_ARCH_BASELINE)
        {
            asm_test_pair(test, BUSTER_S8("tzcntl %ecx,%eax\n"), 0, architecture);
            asm_test_pair(test, BUSTER_S8("lzcntl %ecx,%eax\n"), 0, architecture);
            asm_test_pair(test, BUSTER_S8("bsfl %ecx,%eax\nbsrq %rcx,%rax\n"), 1, architecture);
            asm_test_pair(test, BUSTER_S8("rep bsfw %ecx,%eax\n"), 0, architecture);
            asm_test_pair(test, BUSTER_S8("repne bsfl %ecx,%eax\n"), 0, architecture);
        }
        asm_test_pair(test, BUSTER_S8("rdtscp\n"), rdtscp, architecture);
        asm_test_pair(test, BUSTER_S8(".intel_syntax noprefix\nvpaddd ymm0,ymm1,ymm2\n"), avx2, architecture);
        asm_test_pair(test, BUSTER_S8(".intel_syntax noprefix\nvaddps zmm0,zmm1,zmm2\n"), avx512, architecture);
        asm_test_pair(test, BUSTER_S8(".intel_syntax noprefix\nvmovdqa32 zmm0,[rax]\nvpsubd zmm0,zmm1,zmm2\n"), avx512, architecture);
        asm_test_pair(test, (String8){.pointer = (char*)asm_test_kmov, .length = sizeof(asm_test_kmov) - 1}, masks, architecture);
        for (uint32_t i = 0; i < test->index->begin[BUSTER_X86_MATCH_BUCKETS]; i += 1)
        {
            asm_test_check(test, x86_target_form_allowed(test->index->allowed, test->index->forms[i]), "all indexed records eligible", 0);
        }
    }
}

static void asm_test_target_driver(AsmTest* test, const char* directory)
{
    char input[PATH_MAX];
    char object[PATH_MAX];
    char output[PATH_MAX];
    char errors[PATH_MAX];
    snprintf(input, sizeof(input), "%s/target.S", directory);
    snprintf(object, sizeof(object), "%s/target.o", directory);
    snprintf(output, sizeof(output), "%s/output", directory);
    snprintf(errors, sizeof(errors), "%s/errors", directory);
    static const char* const targets[] = {"-march=x86-64", "-march=x86-64-v2", "-march=x86-64-v3", "-march=x86-64-v4", "-march=znver5", "-march=native"};
    static const char source[] =
        ".intel_syntax noprefix\n"
        "#if defined(__AVX512F__)\nvaddps zmm0,zmm1,zmm2\n"
        "#elif defined(__AVX2__)\nvpaddd ymm0,ymm1,ymm2\n"
        "#else\naddps xmm0,xmm1\n#endif\n";
    bool okay = object_write_file(input, (const uint8_t*)source, sizeof(source) - 1) == OBJECT_ERROR_NONE;
    for (uint32_t i = 0; okay && i < BUSTER_ARRAY_LENGTH(targets); i += 1)
    {
        char* arguments[] = {"/proc/self/exe", "assemble", (char*)targets[i], "-mtune=znver5", "-o", object, input, 0};
        asm_test_check(test, object_test_run(arguments, output, errors) == 0, ".S macros agree with instruction eligibility", targets[i]);
    }
    static const char vector_source[] = ".intel_syntax noprefix\nvpaddd ymm0,ymm1,ymm2\n";
    okay = okay && object_write_file(input, (const uint8_t*)vector_source, sizeof(vector_source) - 1) == OBJECT_ERROR_NONE;
    char* baseline[] = {"/proc/self/exe", "assemble", "-mtune=znver5", "-o", object, input, 0};
    char* v3[] = {"/proc/self/exe", "assemble", "-march=x86-64-v3", "-o", object, input, 0};
    char* order[] = {"/proc/self/exe", "assemble", "--isa=avx2", "-march=x86-64", "-o", object, input, 0};
    char* alias[] = {"/proc/self/exe", "assemble", "-march=x86-64", "--isa=avx2", "-o", object, input, 0};
    okay = okay && object_test_run(baseline, output, errors) == 1 && object_test_run(v3, output, errors) == 0;
    okay = okay && object_test_run(order, output, errors) == 1 && object_test_run(alias, output, errors) == 0;
    asm_test_check(test, okay, "driver default, independent tuning and last target option", 0);
    unlink(input);
    unlink(object);
}

static void asm_test_lex_guard(AsmTest* test)
{
    const long page = sysconf(_SC_PAGESIZE);
    uint8_t* mapping = mmap(0, page * 3, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    bool okay = mapping != MAP_FAILED && mprotect(mapping + page, page, PROT_READ | PROT_WRITE) == 0;
    asm_test_check(test, okay, "guard allocation", 0);
    if (okay)
    {
        static const char text[] = ".intel_syntax noprefix\nmov rax,123\n# comment\n/* multiline\n*/ .ascii \"a\\\"b\"\n";
        for (uint32_t length = 0; length < 1100; length += 1)
        {
            for (uint32_t side = 0; side < 2; side += 1)
            {
                uint8_t* source = side == 0 ? mapping + page : mapping + 2 * page - length;
                for (uint32_t i = 0; i < length; i += 1)
                {
                    source[i] = text[i % (sizeof(text) - 1)];
                }
                asm_test_pair(test, (String8){.pointer = (char*)source, .length = length}, -1, 0);
            }
        }
        munmap(mapping, page * 3);
    }
}

// asm_assemble_code (#147: C's inline assembly), whose records, branch columns, references and failures go into the
// digest, with its scratch arena as it was after it and its output as it was after a failure. `expected` is the record
// count, -1 for a failure.
static AsmCode asm_test_code_pair(AsmTest* test, const char* source, int64_t expected, const char* name)
{
    const String8 text = { .pointer = (char*)source, .length = strlen(source) };
    test->scalar.length = 0;
    test->vector.length = 0;
    // The result in the vector arena, its scratch the scalar one.
    const AsmCode vector = asm_assemble_code(text, test->index, (AsmOptions){ 0 }, &test->vector, &test->scalar);
    const bool restored = test->scalar.length == 0 && (vector.error == 0 || test->vector.length == 0);
    asm_test_check(test, restored, name, "inline code leaves an arena moved");
    asm_test_fold_text(test, vector.error);
    asm_test_fold_u64(test, vector.location);
    asm_test_fold_u64(test, (uint64_t)vector.count | (uint64_t)vector.branch_count << 32);
    asm_test_fold_u64(test, vector.reference_count);
    asm_test_fold(test, vector.records, vector.count * sizeof(X86Instruction));
    asm_test_fold(test, vector.branches, vector.branch_count * sizeof(uint32_t));
    asm_test_fold(test, vector.targets, vector.branch_count * sizeof(uint32_t));
    for (uint32_t i = 0; i < vector.reference_count; i += 1)
    {
        const AsmCodeReference* reference = vector.references + i;
        asm_test_fold_u64(test, (uint64_t)reference->record | (uint64_t)reference->field << 32);
        asm_test_fold_u64(test, (uint64_t)reference->kind);
        asm_test_fold_u64(test, (uint64_t)reference->addend);
        asm_test_fold_u64(test, reference->name.length);
        asm_test_fold(test, reference->name.pointer, reference->name.length);
    }
    asm_test_check(test, expected < 0 ? vector.error != 0 : vector.error == 0 && vector.count == (uint64_t)expected, name, vector.error);
    return vector;
}

static void asm_test_code(AsmTest* test)
{
    X86Target baseline;
    const bool parsed = x86_target_parse("x86-64", 6, &baseline);
    asm_test_check(test, parsed, "inline code: baseline target", 0);
    if (parsed)
    {
        x86_match_initialize(test->index, &baseline);
        test->architecture = X86_ARCH_BASELINE;
        const AsmCode scans = asm_test_code_pair(test, "rep bsfl %ecx,%eax\nrep bsrq %rcx,%rax\n", 2, "inline code: baseline rep scans");
        uint8_t bytes[BUSTER_X86_ENCODER_CAPACITY(2)];
        static const uint8_t expected[] = { 0xf3, 0x0f, 0xbc, 0xc1, 0xf3, 0x48, 0x0f, 0xbd, 0xc1 };
        const int64_t length = scans.error == 0 && x86_validate(scans.records, scans.count) == scans.count ? x86_encode(scans.records, scans.count, bytes, sizeof(bytes), 0, 0) : -1;
        asm_test_check(test, length == sizeof(expected) && memcmp(bytes, expected, sizeof(expected)) == 0, "inline code: baseline rep scan bytes", 0);
    }
    // Every feature, as the C lowering's index has them: a template's instructions are its author's to choose.
    const X86Target everything = { .features = (UINT64_C(1) << X86_FEATURE_COUNT) - 1, .architecture = X86_ARCH_OTHER };
    x86_match_initialize(test->index, &everything);
    test->architecture = X86_ARCH_OTHER;
    // A numeric label backward in a loop: the branch's rel8 form at displacement 0, its target the label's next record.
    const AsmCode loop = asm_test_code_pair(test, "1:\n\taddl $2, %eax\n\tdecl %ecx\n\tjnz 1b", 3, "inline code: a loop");
    asm_test_check(test, loop.branch_count == 1 && loop.branches[0] == 2 && loop.targets[0] == 0 && x86_form_description(loop.records[2].form)->relative_bytes == 1 &&
                         loop.records[2].displacement == 0 && loop.reference_count == 0, "inline code: a loop's branch column", 0);
    // Labels forward, the last one the end (the record count).
    const AsmCode forward = asm_test_code_pair(test, "testl %esi, %esi\n\tjle .Lneg\n\tmovl $5, %eax\n\tjmp .Lend\n.Lneg:\n\tmovl $7, %eax\n.Lend:", 5,
                                               "inline code: labels forward");
    asm_test_check(test, forward.branch_count == 2 && forward.branches[0] == 1 && forward.targets[0] == 4 && forward.branches[1] == 3 && forward.targets[1] == 5,
                   "inline code: forward branches' columns", 0);
    asm_test_code_pair(test, ".intel_syntax noprefix\nmov eax, 1\n.att_syntax prefix\naddl $2, %eax\n", 2, "inline code: the syntax directives");
    asm_test_code_pair(test, "", 0, "inline code: an empty source");
    asm_test_code_pair(test, "  # a comment, %eax\n\n", 0, "inline code: a comment alone");
    asm_test_code_pair(test, "pause\nlfence\nmfence\nsfence\nrdtsc\nrdtscp\n", 6, "inline code: spin hints, fences and timestamp counters");
    asm_test_code_pair(test, "rep nop\nrep; nop\n.intel_syntax noprefix\nrep nop\nrep; nop", 4, "inline code: rep nop spin hints");
    asm_test_code_pair(test, "rep ret\nrepz ret\nrep; ret\nrepz; ret\nrep retq\nrepz; retq\nrepne ret\nrepnz; ret", 8,
                       "inline code: rep ret return-stack hints");
    // The newly admitted processor-state instructions, each a record.
    asm_test_code_pair(test, "cpuid\nxgetbv\nxchgq %rbx,%rsi\nfnstcw (%rax)\nfldcw 2(%rsp)\nfnstsw (%rdx)\nfnclex\nstmxcsr -4(%rsp)\nldmxcsr (%r12)\npcmpeqd %xmm1,%xmm2\n"
                             "bswapl %eax\nbswapq %r9\nfxsave (%rax)\nfxrstor 16(%rsp)\nfxsave64 (%rdi)\nfxrstor64 -512(%rbp)", 16,
                       "inline code: processor-state instructions");
    // Symbols the source doesn't define: references by name, a call's preemptible, the records marked.
    const AsmCode section_name = asm_test_code_pair(test, "leaq .text(%rip), %rax", 1, "inline code: section name stays a symbolic reference");
    asm_test_check(test, section_name.reference_count == 1 && section_name.references[0].name.length == 5 &&
                   memcmp(section_name.references[0].name.pointer, ".text", 5) == 0, "inline code: section reference name", 0);
    const AsmCode symbols = asm_test_code_pair(test, "call external\n\tmovq data+8(%rip), %rax\n\tmovl $sym+4, %eax", 3, "inline code: references");
    const bool marked = symbols.count == 3 && (symbols.records[0].form & BUSTER_X86_FORM_FIXUP) != 0 && (symbols.records[1].form & BUSTER_X86_FORM_FIXUP) != 0 &&
                        (symbols.records[2].form & BUSTER_X86_FORM_FIXUP) != 0;
    const bool referred = symbols.reference_count == 3 && symbols.references[0].record == 0 && symbols.references[0].kind == BUSTER_LINK_FIXUP_CALL &&
                          symbols.references[0].field == X86_FIXUP_DISPLACEMENT && symbols.references[0].name.length == 8 &&
                          memcmp(symbols.references[0].name.pointer, "external", 8) == 0 && symbols.references[1].kind == BUSTER_LINK_FIXUP_PC32 &&
                          symbols.references[1].addend == 8 && symbols.references[2].field == X86_FIXUP_IMMEDIATE && symbols.references[2].kind == BUSTER_LINK_FIXUP_ABS32 &&
                          symbols.references[2].addend == 4;
    asm_test_check(test, marked && referred, "inline code: references' names, kinds, fields and addends", 0);
    // Named labels, at their next records (the last one the end), in the order the source first names them; and the
    // source's own named labels as data, a call's target and a branch's with an addend, which are references to them
    // (the branch's from its rel32 form), beside a branch that branch sizing sizes.
    const AsmCode labels = asm_test_code_pair(test, "leaq here(%rip), %rax\nhere: call here\njmp here+2\njmp here\n.Lend:", 4, "inline code: named labels");
    const bool placed = labels.label_count == 2 && labels.labels[0].record == 1 && labels.labels[0].name.length == 4 &&
                        memcmp(labels.labels[0].name.pointer, "here", 4) == 0 && labels.labels[1].record == 4 && labels.labels[1].name.length == 5 &&
                        memcmp(labels.labels[1].name.pointer, ".Lend", 5) == 0;
    const bool own = labels.reference_count == 3 && labels.references[0].record == 0 && labels.references[0].kind == BUSTER_LINK_FIXUP_PC32 &&
                     labels.references[1].record == 1 && labels.references[1].kind == BUSTER_LINK_FIXUP_CALL && labels.references[2].record == 2 &&
                     labels.references[2].kind == BUSTER_LINK_FIXUP_CALL && labels.references[2].addend == 2 &&
                     (labels.records[2].form & BUSTER_X86_FORM_NUMBER) == X86_FORM_JMP_REL32 && labels.branch_count == 1 && labels.branches[0] == 3 &&
                     labels.targets[0] == 1 && (labels.records[3].form & BUSTER_X86_FORM_FIXUP) == 0;
    asm_test_check(test, placed && own, "inline code: named labels and references to them", 0);
    // Labels another source defines, a .L one among them: references by name, which the caller resolves.
    const AsmCode others = asm_test_code_pair(test, "jne .Lother\n\tleaq x86_test_return(%rip), %rax", 2, "inline code: other sources' labels");
    asm_test_check(test, others.reference_count == 2 && others.label_count == 0 && others.references[0].kind == BUSTER_LINK_FIXUP_CALL &&
                         others.references[0].name.length == 7 && memcmp(others.references[0].name.pointer, ".Lother", 7) == 0 &&
                         x86_form_description(others.records[0].form)->relative_bytes == 4 && others.references[1].kind == BUSTER_LINK_FIXUP_PC32,
                   "inline code: other sources' labels by name", 0);
    // What naked functions' templates take: SSE2's movq (mov's 64-bit form without an XMM operand), the x87's loads and
    // stores of each width, the string instructions with their prefixes (AT&T's l the dword one), the flags, and in
    // Intel syntax AVX-512's 64-bit element moves, memory pushes and pops and an indirect jump.
    asm_test_code_pair(test, "movq 56(%r12), %xmm0\nmovq %xmm1, 160(%r12)\nmovq %rax, %xmm2\nmovq %xmm3, %rcx\nmovq %xmm4, %xmm5\nmovq %rsp, %rbp\n"
                             "movq $5, 8(%rax)\nfstpt 176(%r12)\nfldt (%rax)\nfstpl 8(%rsp)\nflds 4(%rsp)\nrep movsb\nrep stosq\nrepe cmpsb\nrepnz scasw\n"
                             "movsl\nlodsq\npushfq\npopfq\ncld",
                       20, "inline code: naked functions' instructions");
    asm_test_code_pair(test, asm_test_segmented_movq, 12, "inline code: segmented movq encoding choice");
    // MMX's registers (#1846): movq and movd to and from general registers, memory and each other, by both paths.
    const AsmCode mmx = asm_test_code_pair(test, asm_test_mmx, 17, "inline code: MMX's moves");
    asm_test_check(test, mmx.count == 17 && (mmx.records[2].form & BUSTER_X86_FORM_NUMBER) == X86_FORM_MOVQ_MM_M64 &&
                         (mmx.records[3].form & BUSTER_X86_FORM_NUMBER) == X86_FORM_MOVQ_M64_MM && (mmx.records[4].form & BUSTER_X86_FORM_NUMBER) == X86_FORM_MOVQ_MM_MM &&
                         mmx.records[4].reg == 5 && mmx.records[4].rm == 4,
                   "inline code: MMX's movq takes GNU as's forms", 0);
    // musl's templates (#147): its atomics' lock prefixes, as statements of their own (past a semicolon and a line) and
    // on the instruction's line, the exchanges, the bit scans, hlt and the thread pointer's load; its math's SSE
    // instructions, FMA3's and the x87's, fnstsw into %ax and fistpll among them. Each locked instruction is a record of
    // its prefixed form, `lock xchg`'s too (#1846), whose prefix GNU as and clang keep though XCHG to memory is locked.
    const AsmCode atomics = asm_test_code_pair(test, "lock ; cmpxchg %ecx, (%rdx)\nlock cmpxchgq %rcx, 8(%rdx)\nxchg %eax, (%rdx)\nlock ; xadd %eax, (%rdx)\n"
                                                      "lock ; and %eax, (%rdx)\nlock ; or %rax, (%rdx)\nlock\n\n\tincl (%rdx)\nlock ; decl (%rdx)\n"
                                                      "movl %eax, (%rdx) ; lock ; orl $0,(%rsp)\nbsf %rax,%rcx\nbsr %rax,%rcx ; xor $63,%rcx\nhlt\nmov %fs:0,%rax\n"
                                                      "lock xchg %eax, (%rdx)\nlock ; xchgq %rcx, 8(%rdx)",
                                               17, "inline code: musl's atomics");
    asm_test_check(test, atomics.count == 17 && (atomics.records[0].form & BUSTER_X86_FORM_NUMBER) == X86_FORM_LOCK_CMPXCHG_M32_R32 &&
                         (atomics.records[1].form & BUSTER_X86_FORM_NUMBER) == X86_FORM_LOCK_CMPXCHG_M64_R64 &&
                         (atomics.records[6].form & BUSTER_X86_FORM_NUMBER) == X86_FORM_LOCK_INC_M32 &&
                         (atomics.records[9].form & BUSTER_X86_FORM_NUMBER) == X86_FORM_LOCK_OR_M32_IMM8 &&
                         (atomics.records[15].form & BUSTER_X86_FORM_NUMBER) == X86_FORM_LOCK_XCHG_M32_R32 &&
                         (atomics.records[16].form & BUSTER_X86_FORM_NUMBER) == X86_FORM_LOCK_XCHG_M64_R64,
                   "inline code: lock prefixes make the locked forms", 0);
    asm_test_code_pair(test, "sqrtsd %xmm1, %xmm0\nsqrtss %xmm1, %xmm0\ncvtsd2si %xmm0, %rax\ncvtss2si %xmm0, %eax\nvfmadd132sd %xmm1, %xmm2, %xmm0\n"
                             "vfmadd132ss %xmm1, %xmm2, %xmm0\npcmpeqd %xmm0, %xmm0\npsrlq $1, %xmm0\npsrld $1, %xmm0\nandps %xmm1, %xmm0\n"
                             "fsqrt\nfabs\nfrndint\nfprem; fnstsw %ax\nfprem1; fnstsw %ax\nfistpll (%rax)",
                       18, "inline code: musl's math");
    // dr_flac's lzcnt, `rep; bsr`, and tzcnt so: rep as a statement of its own (past a semicolon and a line) and on the
    // line, each lzcnt's or tzcnt's form, whose bytes they are.
    const AsmCode scans = asm_test_code_pair(test, "rep; bsrq %rcx, %rax\nrep\nbsfl %ecx, %eax\nrepz bsr %rax, %rbx\n.intel_syntax noprefix\nrep; bsr rax, rcx\n"
                                                    ".att_syntax prefix\nlzcnt %rcx, %rax\ntzcntw %cx, %ax",
                                             6, "inline code: dr_flac's rep bsr");
    asm_test_check(test, scans.count == 6 && (scans.records[0].form & BUSTER_X86_FORM_NUMBER) == X86_FORM_LZCNT_R64_RM64 &&
                         (scans.records[1].form & BUSTER_X86_FORM_NUMBER) == X86_FORM_TZCNT_R32_RM32 &&
                         (scans.records[2].form & BUSTER_X86_FORM_NUMBER) == X86_FORM_LZCNT_R64_RM64 &&
                         (scans.records[3].form & BUSTER_X86_FORM_NUMBER) == X86_FORM_LZCNT_R64_RM64,
                   "inline code: rep bsr and rep bsf are lzcnt's and tzcnt's forms", 0);
    // asm_assemble_code has no section or label directives; the same instruction corpus remains valid as a template.
    asm_test_code_pair(test, asm_test_kmov, 40, "inline code: every mask move form in both syntaxes");
    const AsmCode intel = asm_test_code_pair(test, ".intel_syntax noprefix\nvmovdqu64 zmm0, zmmword ptr [rdi + 192]\nvmovdqa64 zmmword ptr [rdi], zmm15\n"
                                                   "push qword ptr [rdi + 128]\npop qword ptr [rdi + 128]\njmp qword ptr [rip + target]\nrep movsb\n.att_syntax prefix\n",
                                             6, "inline code: naked functions' Intel instructions");
    asm_test_check(test, intel.reference_count == 1 && intel.references[0].record == 4 && intel.references[0].kind == BUSTER_LINK_FIXUP_PC32,
                   "inline code: an indirect jump's RIP-relative reference", 0);
    // A loop's and a jrcxz's branch to a label of the source's, with no sized branch between (#1839's item 4): a record
    // whose rel8 displacement the assembler fixed, no branch of the columns', no reference.
    const AsmCode looped = asm_test_code_pair(test, "1:\nnop\nloop 1b\njrcxz 2f\nincl %eax\n2:", 4, "inline code: loop and jrcxz to their own labels");
    asm_test_check(test, looped.count == 4 && looped.branch_count == 0 && looped.reference_count == 0 && looped.records[1].form == X86_FORM_LOOP_REL8 &&
                         looped.records[1].displacement == -3 && looped.records[2].form == X86_FORM_JRCXZ_REL8 && looped.records[2].displacement == 2,
                   "inline code: loop's and jrcxz's displacements fixed to their labels", 0);
    // What it refuses: directives but the syntax's, 32-bit addresses (#2339, whose 67 a record has no room for), its
    // numeric labels and `.` but as a jmp's or jcc's target without an addend, undefined numeric labels, a dword string
    // instruction's l in Intel syntax, an address mixing 32- and 64-bit registers, and what the matcher doesn't take.
    static const char* const refused[] = {
        "leal (%eax,%ecx), %eax",
        ".intel_syntax noprefix\nmov eax, dword ptr [eip+x]",
        ".byte 0x90",
        ".globl x\nx: nop",
        ".section .data\n.long 1",
        ".p2align 4\nnop",
        "loop 1f\njmp 2f\n2: nop\n1:",
        "call 1f\n1:",
        "jmp 1f+2\n1: nop",
        "leaq 1f(%rip), %rax\n1:",
        "leaq .(%rip), %rax",
        "loop here+1\nhere: nop",
        "jmp 9f",
        ".intel_syntax noprefix\nrep movsl",
        "fstp (%rax)",
        "fistp (%rax)",
        "lock",
        "lock ;",
        "lock\nx: incl (%rdx)",
        "lock incl %eax",
        "lock ; movl %eax, (%rdx)",
        "rep",
        "rep ;\n.intel_syntax noprefix",
        "repne bsr %rax, %rcx",
        "rep bsrb %al, %cl",
        "rep retl",
        "repne retl",
        "bogus %eax",
        "movl (%rax,%ecx), %eax",
        ".intel_syntax noprefix\nmov eax, [ecx+rdx]",
        "pause %eax",
        "rdtsc %eax",
        "rep nop %eax",
        "rep; nop %eax",
        ".cfi_startproc\nnop\n.cfi_endproc",
    };
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(refused); i += 1)
    {
        const AsmCode code = asm_test_code_pair(test, refused[i], -1, refused[i]);
        // A numeric label or `.` as data or a call's target, and a loop's branch over a branch that branch sizing sizes or with
        // an addend, are for the whole assembler (#1845, #1839): the failure asks for it, as a
        // directive's does; an undefined numeric label and the matcher's refusals don't.
        const bool whole = i < 12 || i + 1 == BUSTER_ARRAY_LENGTH(refused);
        asm_test_check(test, code.directive == whole, refused[i], whole ? "the template is for the whole assembler" : "the template isn't for the whole assembler");
    }
    // A failure without room: nothing kept in either arena.
    Arena tiny = arena_reserve(4096);
    tiny.length = 16;
    tiny.capacity = 64;
    const AsmCode exhausted = asm_assemble_code(BUSTER_S8("nop\nnop\nnop\n"), test->index, (AsmOptions){0}, &test->vector, &tiny);
    asm_test_check(test, exhausted.error != 0 && exhausted.count == 0 && tiny.length == 16, "inline code: an exhausted scratch arena keeps nothing", 0);
    tiny.capacity = 4096;
    arena_release(&tiny);
}

static void asm_test_valid_batches(AsmTest* test, uint64_t* random)
{
    static const char* const registers[] = {"rax", "rcx", "rdx", "rbx", "rsi", "rdi", "r8", "r9", "r10", "r11", "r12", "r13", "r14", "r15"};
    static const char* const mnemonics[] = {"mov", "add", "sub", "xor", "and", "or", "cmp"};
    char storage[8192 + 64];
    for (uint32_t placement = 0; placement < 64; placement += 1)
    {
        char* source = storage + placement;
        for (uint32_t n = 0; n <= 65; n += 1)
        {
            uint32_t length = snprintf(source, 8192, ".intel_syntax noprefix\n");
            for (uint32_t row = 0; row < n; row += 1)
            {
                const char* mnemonic = mnemonics[asm_test_random(random) % BUSTER_ARRAY_LENGTH(mnemonics)];
                const char* destination = registers[asm_test_random(random) % BUSTER_ARRAY_LENGTH(registers)];
                if (asm_test_random(random) & 1)
                {
                    const char* value = registers[asm_test_random(random) % BUSTER_ARRAY_LENGTH(registers)];
                    length += snprintf(source + length, 8192 - length, "%s %s,%s\n", mnemonic, destination, value);
                }
                else
                {
                    const int value = (int)(asm_test_random(random) % 200000001) - 100000000;
                    length += snprintf(source + length, 8192 - length, "%s %s,%d\n", mnemonic, destination, value);
                }
            }
            asm_test_pair(test, (String8){.pointer = source, .length = length}, 1, 0);
        }
    }
}

// A source through both paths, then the bytes of one of its atoms: 1 is .text, 2 the next section the source opens.
static void asm_test_bytes(AsmTest* test, const char* source, AtomId atom, const uint8_t* expected, uint32_t size, const char* name)
{
    const AsmResult result = asm_test_pair(test, (String8){.pointer = (char*)source, .length = strlen(source)}, 1, 0);
    const bool same = result.error == 0 && atom < result.link.atoms.count && result.link.atoms.size[atom] == size && memcmp(result.link.atoms.bytes[atom], expected, size) == 0;
    asm_test_check(test, same, name, result.error);
}

// The tokens' cached registers and kinds' bytes (asm_cache_registers) of made sources: words that name registers of
// every class, short words that name none, words of nine bytes and more, and punctuation, in every mix from no word
// to words alone, so that the words packed for a classification come from one to many records and wait across them;
// the source ends in a word, in a newline or in punctuation, and the short ones lie whole in the last eight bytes.
// Each word of eight bytes or fewer has its register as the grammar reads its spelling (asm_register), or none; any
// other token has nothing cached; each token's byte is its kind, a word's and a string's 255.
static void asm_test_register_cache(AsmTest* test, uint64_t* random)
{
    static const char* const words[] = {
        "rax", "eax", "ax", "al", "ah", "r8", "r15d", "r10w", "r9b", "sil", "rsp", "rip", "eip", "xmm0", "xmm31", "ymm15", "zmm7", "k1", "k7", "mm3", "st", "cr0", "dr7", "es", "gs",
        "RAX", "Xmm5", "r16", "xmm32", "xmm00", "r08", "k8", "mm8", "nop", "mov", "movl", "ret", "a", "x", "label1", "abcdefgh", "12345678", "0x10", ".L1",
        "abcdefghi", "long_symbol_name", "xmm0xmm0x", "rax_rax_rax", "_ZN3foo3barEv",
    };
    static const char punctuation[] = "%$,()[]{}:*+-\n\n";
    static char source[4096];
    static uint8_t codes[4096 + 128];
    for (uint32_t round = 0; round < 6000; round += 1)
    {
        const uint32_t tokens = (uint32_t)(asm_test_random(random) % (round < 2000 ? 12 : 300));
        const uint32_t wordy = (uint32_t)(asm_test_random(random) % 17);
        const uint32_t ending = (uint32_t)(asm_test_random(random) % 3);
        uint32_t length = 0;
        for (uint32_t i = 0; i < tokens || (ending == 0 && i == tokens); i += 1)
        {
            const uint64_t value = asm_test_random(random);
            if (value % 16 < wordy || i == tokens)
            {
                // A word, after a space where a word precedes it.
                const char* word = words[(value >> 8) % BUSTER_ARRAY_LENGTH(words)];
                const bool spaced = length != 0 && source[length - 1] != '\n' && strchr(punctuation, source[length - 1]) == 0;
                length += (uint32_t)snprintf(source + length, sizeof(source) - length, "%s%s", spaced ? " " : "", word);
            }
            else
            {
                source[length++] = punctuation[(value >> 8) % (sizeof(punctuation) - 1)];
            }
        }
        if (ending == 1)
        {
            source[length++] = '\n';
        }
        test->vector.length = 0;
        AsmParser parser = { .source = { .pointer = source, .length = length }, .tokens = BUSTER_ARENA_PUSH_ARRAY(&test->vector, AsmToken, length + 4), .codes = codes };
        bool cached = parser.tokens != 0;
        bool coded = cached;
        if (cached)
        {
            asm_lex_vector(&parser);
            // Bytes the cache must write over, the source's end among them.
            memset(codes, 1, sizeof(codes));
            asm_cache_registers(&parser);
            for (uint32_t i = 0; i < parser.token_count; i += 1)
            {
                const AsmToken token = parser.tokens[i];
                const String8 text = { .pointer = source + token.start, .length = token.end - token.start };
                uint32_t expected = 0;
                if (token.kind == BUSTER_ASM_WORD && text.length <= 8)
                {
                    X86Operand reference = { 0 };
                    const bool found = asm_register(text, &reference);
                    expected = BUSTER_ASM_REGISTER_CACHED | (found ? X86_OPERAND_REGISTER | (uint32_t)reference.reg << 8 | (uint32_t)reference.class << 16 | (uint32_t)reference.width << 24 : 0);
                }
                cached &= token.reserved == expected;
                coded &= codes[i] == (token.kind < 255 ? token.kind : 255);
            }
        }
        asm_test_check(test, cached, "each short word's register is cached in its own token, and nothing in any other", 0);
        asm_test_check(test, coded, "each token's kind is in its byte", 0);
    }
}

// A statement's error, by its message and its byte.
static void asm_test_marks_error(AsmTest* test, const char* source, uint32_t length, const char* message, uint32_t location, const char* name)
{
    const AsmResult result = asm_test_pair(test, (String8){.pointer = (char*)source, .length = length}, 0, 0);
    asm_test_check(test, result.error != 0 && strcmp(result.error, message) == 0 && result.location == location, name, result.error);
}

// The statements' ends, the operands' commas and the failing delimiters (asm_token_marks), which the parser reads as
// bits. Through the assembler: an instruction whose operand holds commas inside its delimiters, one whose immediate is
// 70 parentheses deep (deeper than a block of 64 tokens), and the delimiters' three errors, each after 0 to 140 tokens
// of other statements, so that the instruction's tokens fall at every place of a block and across two. Then the marks
// alone, of made token kinds: statements of words, commas and delimiters, with runs of delimiters to 150 deep and, one
// round in four, to about 256 and 512 deep, whose commas outside every delimiter, delimiters closed with none open and
// ends with one still open the maker knows as it writes them; a delimiter that fails is followed by more of its
// statement and by other statements in its block.
static void asm_test_token_marks(AsmTest* test, uint64_t* random)
{
    static const uint8_t nested[] = { 0x8b, 0x4c, 0x58, 0x04 };
    static const uint8_t deep[] = { 0xb8, 0x01, 0x00, 0x00, 0x00 };
    for (uint32_t leading = 0; leading <= 140; leading += 1)
    {
        char source[2048];
        uint8_t expected[128];
        uint32_t length = (uint32_t)snprintf(source, sizeof(source), ".text\n");
        uint32_t bytes = 0;
        for (uint32_t i = 0; i < leading / 2; i += 1)
        {
            length += (uint32_t)snprintf(source + length, sizeof(source) - length, "nop\n");
            expected[bytes++] = 0x90;
        }
        if (leading & 1)
        {
            source[length++] = '\n';
        }
        const uint32_t statement = length;
        memcpy(expected + bytes, nested, sizeof(nested));
        expected[bytes + sizeof(nested)] = 0xc3;
        snprintf(source + statement, sizeof(source) - statement, "movl 4(%%rax,%%rbx,2), %%ecx\nret\n");
        asm_test_bytes(test, source, 1, expected, bytes + sizeof(nested) + 1, "commas inside an operand's delimiters separate no operands");
        uint32_t end = statement + (uint32_t)snprintf(source + statement, sizeof(source) - statement, "movl $");
        memset(source + end, '(', 70);
        source[end + 70] = '1';
        memset(source + end + 71, ')', 70);
        const uint32_t closed = end + 141;
        snprintf(source + closed, sizeof(source) - closed, ", %%eax\nret\n");
        memcpy(expected + bytes, deep, sizeof(deep));
        expected[bytes + sizeof(deep)] = 0xc3;
        asm_test_bytes(test, source, 1, expected, bytes + sizeof(deep) + 1, "an operand 70 delimiters deep is one operand");
        // One more closed than opened, at the 71st; and one fewer, which the statement's end finds.
        end = closed + (uint32_t)snprintf(source + closed, sizeof(source) - closed, "), %%eax\nret\n");
        asm_test_marks_error(test, source, end, "unmatched operand delimiter", closed, "a delimiter closed with none open names its byte, 70 deep before it");
        end = closed - 1 + (uint32_t)snprintf(source + closed - 1, sizeof(source) - closed + 1, ", %%eax\nmovl 4(%%rax), %%ecx\n");
        asm_test_marks_error(test, source, end, "unclosed operand delimiter", statement, "a delimiter left open names its instruction, 70 deep");
        end = statement + (uint32_t)snprintf(source + statement, sizeof(source) - statement, "movl 4)%%rax, %%ecx\nmovl 4(%%rax), %%ecx\n");
        asm_test_marks_error(test, source, end, "unmatched operand delimiter", statement + 6, "a delimiter closed with none open names its byte");
        end = statement + (uint32_t)snprintf(source + statement, sizeof(source) - statement, "movl 4(%%rax,%%rbx, %%ecx\nmovl 4(%%rax), %%ecx)\n");
        asm_test_marks_error(test, source, end, "unclosed operand delimiter", statement, "a delimiter left open names its instruction");
        end = statement + (uint32_t)snprintf(source + statement, sizeof(source) - statement, "movl ,%%eax)\n");
        asm_test_marks_error(test, source, end, "empty operand or too many operands", statement, "an empty operand before a delimiter closed with none open is the error");
        end = statement + (uint32_t)snprintf(source + statement, sizeof(source) - statement, "movl %%eax,,(%%ecx\n");
        asm_test_marks_error(test, source, end, "empty operand or too many operands", statement, "an empty operand before a delimiter left open is the error");
        // Nothing after a delimiter closed with none open is read: not an empty operand, nor the end it leaves empty.
        end = statement + (uint32_t)snprintf(source + statement, sizeof(source) - statement, "movl 4),,%%eax\n");
        asm_test_marks_error(test, source, end, "unmatched operand delimiter", statement + 6, "a delimiter closed with none open is the error before an empty operand after it");
        end = statement + (uint32_t)snprintf(source + statement, sizeof(source) - statement, "movl %%eax,)\n");
        asm_test_marks_error(test, source, end, "unmatched operand delimiter", statement + 10, "a delimiter closed with none open where an operand starts names its byte");
        end = statement + (uint32_t)snprintf(source + statement, sizeof(source) - statement, "movl %%eax,%%ecx]\n");
        asm_test_marks_error(test, source, end, "unmatched operand delimiter", statement + 14, "a delimiter closed with none open after the last operand names its byte");
    }
    enum { TOKENS = 1024, WORDS = TOKENS / 64 + 1 };
    static uint8_t codes[WORDS * 64];
    static const uint8_t opening[] = { '(', '[', '{' };
    static const uint8_t closing[] = { ')', ']', '}' };
    for (uint32_t round = 0; round < 4000; round += 1)
    {
        uint64_t lines[WORDS] = { 0 };
        uint64_t commas[WORDS] = { 0 };
        uint64_t faults[WORDS] = { 0 };
        uint64_t marked_lines[WORDS];
        uint64_t marked_commas[WORDS];
        uint64_t marked_faults[WORDS];
        const uint32_t count = (uint32_t)(asm_test_random(random) % (TOKENS + 1));
        // How often a statement ends, and how often a delimiter opens against closes: the rounds differ in depth.
        const uint32_t ends = 2 + (uint32_t)(asm_test_random(random) % 40);
        const uint32_t opens = 1 + (uint32_t)(asm_test_random(random) % 5);
        // One round in four nests to where a byte's count of the open delimiters comes round, 256 and 512 deep, and
        // stays about there: no comma, statement's end or delimiter closed that deep is one with none open.
        const bool deep = round % 4 == 0;
        uint32_t depth = 0;
        uint32_t run = 0;
        uint32_t statements = 1;
        for (uint32_t at = 0; at <= count; at += 1)
        {
            const uint64_t value = asm_test_random(random);
            const uint32_t choice = (uint32_t)(value % 16);
            const uint64_t bit = UINT64_C(1) << (at & 63);
            uint8_t code = 255;
            if (at == count || (run == 0 && (value >> 8) % ends == 0))
            {
                // A statement's end, the source's among them: it fails with a delimiter open.
                code = '\n';
                lines[at >> 6] |= bit;
                faults[at >> 6] |= depth != 0 ? bit : 0;
                statements += at < count ? 1 : 0;
                depth = 0;
            }
            else if (run != 0 || choice < opens)
            {
                // A delimiter opened, and at times the first of a run of them.
                code = opening[(value >> 16) % 3];
                depth += 1;
                const uint32_t landing = ((value >> 40) % 4 == 0 ? 508u : 252u) + (uint32_t)((value >> 32) % 8);
                const uint32_t length = deep ? (landing > depth ? landing - depth : 0) : (uint32_t)((value >> 32) % 150);
                run = run != 0 ? run - 1 : (value >> 20) % (deep ? 4 : 64) == 0 ? length : 0;
            }
            else if (choice < 6)
            {
                // A delimiter closed, of any kind: it fails with none open, and leaves none open.
                code = closing[(value >> 16) % 3];
                faults[at >> 6] |= depth == 0 ? bit : 0;
                depth -= depth != 0 ? 1 : 0;
            }
            else if (choice < 10)
            {
                code = ',';
                commas[at >> 6] |= depth == 0 ? bit : 0;
            }
            else if (choice < 12)
            {
                code = (uint8_t)"%$:*+-"[(value >> 16) % 6];
            }
            codes[at] = code;
        }
        // The source's end is the marks' to write.
        codes[count] = 0;
        AsmParser parser = { .token_count = count, .codes = codes, .line_bits = marked_lines, .comma_bits = marked_commas, .fault_bits = marked_faults };
        asm_token_marks(&parser);
        const uint32_t words = count / 64 + 1;
        asm_test_check(test, memcmp(marked_lines, lines, words * sizeof(uint64_t)) == 0 && parser.instruction_capacity == statements, "the statements' ends are marked and counted", 0);
        asm_test_check(test, memcmp(marked_commas, commas, words * sizeof(uint64_t)) == 0, "the commas outside every delimiter are marked", 0);
        asm_test_check(test, memcmp(marked_faults, faults, words * sizeof(uint64_t)) == 0, "the failing delimiters are marked", 0);
    }
}

// Code padding of every length to 135 bytes, and of 200 and 255, after an instruction and after data: GNU as pads with
// its NOPs, starts with a nop after data and jumps over the rest past 87 bytes. Then fills of 0x90 and 0xcc, maximum
// skips, padding that follows padding, and each section keeping its own last statement across section changes.
static String8 asm_test_padding_source(char* source, uint32_t capacity)
{
    uint32_t length = snprintf(source, capacity, ".text\npadding:\n");
    for (uint32_t padding = 1; padding <= 137; padding += 1)
    {
        const uint32_t bytes = padding <= 135 ? padding : padding == 136 ? 200 : 255;
        for (uint32_t data = 0; data < 2; data += 1)
        {
            length += snprintf(source + length, capacity - length, ".p2align 8\n.zero %u\n%s\n.p2align 8\n", 255 - bytes, data != 0 ? ".byte 0x90" : "nop");
        }
    }
    length += snprintf(source + length, capacity - length,
                       "nop\n.p2align 4,,7\nnop\n.p2align 4,0x90,15\n.byte 1\n.p2align 4,0x90\nnop\n.p2align 4,0xcc\n"
                       ".byte 1\n.data\nnop\n.text\n.p2align 4\nnop\n.data\n.byte 1\n.text\n.p2align 4\n.byte 1\n.balign 2\n.balign 16\nret\n");
    return (String8){.pointer = source, .length = length < capacity ? length : 0};
}

// Whether this GNU as pads code as binutils 2.47 does, which the padding fixture's exact comparison assumes: 2.42
// orders its long NOPs differently. After a nop, 2.47 pads 31 bytes as a 9-byte NOP and then two 11-byte ones.
static bool asm_test_gas_pads_like_2_47(AsmTest* test, const char* directory)
{
    // A label, without which GNU as writes no symbol table, and object_view_open refuses the object.
    static const char probe[] = "f: nop\n.p2align 5\nret\n";
    static const uint8_t expected[] =
        {
            0x90,
            0x66, 0x0f, 0x1f, 0x84, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x66, 0x66, 0x2e, 0x0f, 0x1f, 0x84, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x66, 0x66, 0x2e, 0x0f, 0x1f, 0x84, 0x00, 0x00, 0x00, 0x00, 0x00,
            0xc3,
    };
    char source[PATH_MAX];
    char object[PATH_MAX];
    char output[PATH_MAX];
    char errors[PATH_MAX];
    snprintf(source, sizeof(source), "%s/oracle.s", directory);
    snprintf(object, sizeof(object), "%s/oracle.o", directory);
    snprintf(output, sizeof(output), "%s/output", directory);
    snprintf(errors, sizeof(errors), "%s/errors", directory);
    char* arguments[] = {"as", "--64", "-o", object, source, 0};
    unlink(object);
    bool same = object_write_file(source, (const uint8_t*)probe, sizeof(probe) - 1) == OBJECT_ERROR_NONE && oracle_epoch_file(source) && asm_test_tool(arguments, object, output, errors) == 0;
    const String8 bytes = same ? object_test_read_file(&test->vector, object) : (String8){0};
    ObjectView view;
    char error[256] = {0};
    same = same && object_view_open(&view, (const uint8_t*)bytes.pointer, bytes.length, true, error, sizeof(error));
    bool found = false;
    for (uint64_t i = 1; same && !found && i < view.section_count; i += 1)
    {
        const char* name = object_view_section_name(&view, i);
        found = name != 0 && strcmp(name, ".text") == 0;
        same = !found || (view.sections[i].sh_size == sizeof(expected) && memcmp(view.file + view.sections[i].sh_offset, expected, sizeof(expected)) == 0);
    }
    return same && found;
}

// The driver reads regular files and streams beyond its old fixed buffer, with rollback on allocation or offset
// limits. Large comments keep the token table small while exercising actual source bytes in both lexer paths.
// Model the callback boundary with initialized bytes whose shadow was not written by libc. In MSan builds the
// destination must become readable without clearing the original fwrite input's poison or the next arena byte.
static void asm_test_print_callback(AsmTest* test)
{
    static const uint32_t counts[] = { 0, 1, 15, 16, 17, 31, 32, 33 };
    Arena arena = arena_reserve(4096);
    for (uint32_t c = 0; c < sizeof(counts) / sizeof(counts[0]); c += 1)
    {
        uint8_t input[64];
        for (uint32_t i = 0; i < sizeof(input); i += 1)
        {
            input[i] = i % 5 == 0 ? 0 : (uint8_t)(i + 1);
        }
        arena_pop_to(&arena, 0);
        uint8_t* storage = arena_push(&arena, 128, 1);
        const bool ready = storage != NULL;
        asm_test_check(test, ready, "cookie-write boundary fixture storage", 0);
        if (ready)
        {
            memset(storage, 0xa5, 128);
            // Commit the page before poisoning shadow, so the callback's small append maps no new page.
            arena_pop_to(&arena, 1);
            String8 printed = { .pointer = (char*)storage };
            AsmPrintBuffer buffer = { .arena = &arena, .source = &printed };
            const uint32_t count = counts[c];
#if __has_feature(memory_sanitizer)
            const uint32_t poisoned = count / 2;
            __msan_poison(input + poisoned, 1);
            __msan_poison(storage, count + 2);
#endif
            const ssize_t copied = asm_print_write(&buffer, (const char*)input, count);
#if __has_feature(memory_sanitizer)
            const bool shadow = __msan_test_shadow(storage, count + 1) == -1 &&
                                __msan_test_shadow(input, sizeof(input)) == (intptr_t)poisoned &&
                                __msan_test_shadow(storage + count + 1, 1) == 0;
            asm_test_check(test, shadow, "cookie write defines only its appended output and preserves source/guard poison", 0);
            // Restore the artificial poison only where the byte-value checks below read it.
            __msan_unpoison(input + poisoned, 1);
            __msan_unpoison(storage + count + 1, 1);
#endif
            const bool exact = copied == (ssize_t)count && !buffer.failed && printed.length == count && arena.length == count + 1 &&
                               memcmp(storage, input, count) == 0 && storage[count] == 0 && storage[count + 1] == 0xa5;
            asm_test_check(test, exact, "cookie write appends exact binary bytes, a terminator and no extra byte", 0);
        }
    }
    arena_release(&arena);
}

static void asm_test_reader(AsmTest* test, const char* directory)
{
    static const char text[] = "nop\nret\n";
    Arena arena = arena_reserve(1ull << 32);
    int ends[2];
    bool okay = pipe(ends) == 0;
    if (okay)
    {
        okay = write(ends[1], text, sizeof(text) - 1) == sizeof(text) - 1;
        close(ends[1]);
        String8 source;
        okay = okay && asm_read_descriptor(ends[0], &arena, &source) && source.length == sizeof(text) - 1 && memcmp(source.pointer, text, source.length) == 0;
        okay = okay && arena.length == (uint64_t)((uint8_t*)source.pointer - arena.base) + source.length + 1;
        close(ends[0]);
    }
    asm_test_check(test, okay, "assembly input read from a pipe to its end", 0);
    // A pipe has no size: grow past two initial buffers, without requiring the maximum source reservation.
    okay = pipe(ends) == 0;
    if (okay)
    {
        const pid_t child = fork();
        if (child == 0)
        {
            static const uint8_t chunk[1u << 16];
            close(ends[0]);
            uint64_t left = (1u << 17) + 1;
            ssize_t written = 1;
            while (left != 0 && written > 0)
            {
                written = write(ends[1], chunk, left < sizeof(chunk) ? left : sizeof(chunk));
                left -= written > 0 ? (uint64_t)written : 0;
            }
            _exit(left == 0 ? 0 : 1);
        }
        close(ends[1]);
        String8 source;
        okay = child > 0 && asm_read_descriptor(ends[0], &arena, &source) && source.length == (1u << 17) + 1;
        okay = okay && source.pointer[0] == 0 && source.pointer[source.length - 1] == 0 && source.pointer[source.length] == 0;
        close(ends[0]);
        if (child > 0)
        {
            int status = 0;
            okay = waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0 && okay;
        }
    }
    asm_test_check(test, okay, "assembly stream grows beyond its first buffer", 0);
    for (uint32_t overflow = 0; overflow < 2; overflow += 1)
    {
        uint8_t bytes[64];
        memset(bytes, 'x', sizeof(bytes));
        Arena small = {
            .base = bytes,
            .capacity = sizeof(bytes),
            .length = 7,
        };
        static const uint8_t input[57];
        okay = pipe(ends) == 0;
        if (okay)
        {
            const uint32_t length = 56 + overflow;
            okay = write(ends[1], input, length) == length;
            close(ends[1]);
            String8 read = {0};
            const bool accepted = asm_read_descriptor(ends[0], &small, &read);
            okay = okay && accepted == (overflow == 0) && bytes[0] == 'x' && bytes[6] == 'x';
            okay = okay && (overflow == 0 ? read.length == 56 && read.pointer[56] == 0 && small.length == sizeof(bytes) : read.pointer == NULL && small.length == 7);
            close(ends[0]);
        }
        asm_test_check(test, okay, overflow == 0 ? "assembly stream fits the arena exactly" : "assembly stream capacity failure rolls back", 0);
    }
    char large[PATH_MAX];
    snprintf(large, sizeof(large), "%s/large.s", directory);
    const int fd = open(large, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    okay = fd >= 0 && ftruncate(fd, BUSTER_ASM_MAX_SOURCE + 1) == 0;
    if (fd >= 0)
    {
        close(fd);
    }
    String8 source;
    const uint64_t before = arena.length;
    okay = okay && !asm_read_file(large, &arena, &source) && arena.length == before && source.pointer == 0;
    asm_test_check(test, okay, "unrepresentable assembly file refused before allocation", 0);
    const String8 invalid_source = {
        .pointer = (char*)text,
        .length = (uint64_t)BUSTER_ASM_MAX_SOURCE + 1,
    };
    const AsmResult unrepresentable = asm_assemble(invalid_source, test->index, (AsmOptions){0}, &arena);
    asm_test_check(test, unrepresentable.error != NULL && strstr(unrepresentable.error, "32-bit") != NULL && arena.length == before,
                   "unrepresentable assembly slice refused before reading", 0);
    AsmParser too_many = {
        .arena = &arena,
        .token_count = BUSTER_ASM_MAX_TOKENS + 1,
    };
    asm_parse_source(&too_many);
    asm_test_check(test, too_many.result.error != NULL && strstr(too_many.result.error, "symbol-table") != NULL && arena.length == before,
                   "unrepresentable assembly token table refused before allocation", 0);
    unlink(large);
    // A source past the former 64 MiB bound reaches the parser and assembles. One comment line keeps its token table
    // small; the source itself proves the read and lexer bounds.
    const int big_fd = open(large, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    uint8_t chunk[1u << 16];
    memset(chunk, 'x', sizeof(chunk));
    uint64_t left = 65u << 20;
    okay = big_fd >= 0 && write(big_fd, "#", 1) == 1;
    while (okay && left != 0)
    {
        const uint64_t count = left < sizeof(chunk) ? left : sizeof(chunk);
        okay = write(big_fd, chunk, count) == (ssize_t)count;
        left -= count;
    }
    okay = okay && write(big_fd, "\nret\n", 5) == 5;
    if (big_fd >= 0)
    {
        close(big_fd);
    }
    arena.length = 0;
    source = (String8){0};
    okay = okay && asm_read_file(large, &arena, &source) && source.length > (64u << 20) && source.length < BUSTER_ASM_MAX_SOURCE;
    asm_test_check(test, okay, "assembly file beyond 64 MiB is read", 0);
    const uint64_t source_end = arena.length;
    if (okay)
    {
        AsmResult assembled = asm_assemble(source, test->index, (AsmOptions){0}, &arena);
        const bool code = assembled.error == NULL && assembled.link.atoms.count > 1 && assembled.link.atoms.size[1] == 1 &&
                          assembled.link.atoms.bytes[1][0] == 0xc3;
        asm_test_check(test, code, "assembly beyond 64 MiB emits ret", assembled.error);
        arena_pop_to(&arena, source_end);
    }
    // The .S printer's stream also grows beyond 64 MiB; its bytes belong directly to the caller's arena.
    Arena printed_arena = arena_reserve(1ull << 28);
    String8 printed = {.pointer = arena_push(&printed_arena, 1, 1)};
    AsmPrintBuffer buffer = {
        .arena = &printed_arena,
        .source = &printed,
    };
    FILE* stream = okay && printed.pointer != NULL ? fopencookie(&buffer, "w", (cookie_io_functions_t){.write = asm_print_write}) : NULL;
    bool streamed = stream != NULL;
    for (uint64_t at = 0; streamed && at < source.length; )
    {
        const uint64_t count = source.length - at < sizeof(chunk) ? source.length - at : sizeof(chunk);
        streamed = fwrite(source.pointer + at, 1, count, stream) == count;
        at += count;
    }
    if (stream != NULL)
    {
        streamed = fclose(stream) == 0 && streamed;
    }
    streamed = streamed && !buffer.failed && printed.length == source.length && printed.pointer[printed.length] == 0 &&
               memcmp(printed.pointer, source.pointer, source.length) == 0 && printed_arena.length == printed.length + 1;
    asm_test_check(test, streamed, "preprocessed assembly output grows past 64 MiB in place", 0);
    arena_release(&printed_arena);
    // The real preprocessor path must close a failed output stream and roll back the destination, including when
    // libc buffered the write until fflush/fclose. Only the already-owned prefix remains.
    uint8_t small_bytes[8];
    memset(small_bytes, 'x', sizeof(small_bytes));
    Arena small = {
        .base = small_bytes,
        .capacity = sizeof(small_bytes),
        .length = 7,
    };
    const PPOptions options = {0};
    const bool written = object_write_file(large, (const uint8_t*)text, sizeof(text) - 1) == OBJECT_ERROR_NONE;
    const bool refused = written && !asm_preprocess_file(large, options, &small, &source);
    asm_test_check(test, refused && small.length == 7 && small_bytes[0] == 'x' && small_bytes[6] == 'x' &&
                         source.pointer == NULL && source.length == 0, "preprocessed assembly output failure rolls back", 0);
    unlink(large);
    arena_release(&arena);
}

// .S pastes and '$' as assembler-with-cpp has them, through both preprocessor kernels and without external tools:
// `$ ## X` is $7 and `% ## eax` is %eax, as in GCC and Clang. A comment holds 20,000 pp-numbers whose '$' splits each
// into five tokens, more than their dollars would bound.
// Check -E's text with the external consumer: our assembler tolerates spaces beside '$', while GNU as does not.
static void asm_test_preprocessed_spacing(AsmTest* test, const char* directory)
{
    char input[PATH_MAX];
    char printed[PATH_MAX];
    char object[PATH_MAX];
    char output[PATH_MAX];
    char errors[PATH_MAX];
    snprintf(input, sizeof(input), "%s/dollar-spacing.S", directory);
    snprintf(printed, sizeof(printed), "%s/dollar-output.s", directory);
    snprintf(object, sizeof(object), "%s/dollar-output.o", directory);
    snprintf(output, sizeof(output), "%s/output", directory);
    snprintf(errors, sizeof(errors), "%s/errors", directory);
    // The parameters check argument boundaries; a fixed body keeps parameter substitution out of this regression.
    static const char source[] =
        ".text\n.macro load value, reg\nmovl $5, %eax\n.endm\n"
        "#define V 5\nload $V %eax\nfoo$bar: jmp foo$bar\n";
    static const uint8_t expected[] = {0xb8, 0x05, 0x00, 0x00, 0x00, 0xeb, 0xfe};
    const bool written = object_write_file(input, (const uint8_t*)source, sizeof(source) - 1) == OBJECT_ERROR_NONE;
    Arena files = arena_reserve(1ull << 24);
    char* preprocess[] = {"/proc/self/exe", "-E", "-P", "-x", "assembler-with-cpp", "-o", printed, input, 0};
    char* assemble[] = {"as", "--64", "-o", object, printed, 0};
    unlink(object);
    bool okay = written && object_test_run(preprocess, output, errors) == 0 && oracle_epoch_file(printed) && asm_test_tool(assemble, object, output, errors) == 0;
    const String8 bytes = okay ? object_test_read_file(&files, object) : (String8){0};
    ObjectView view;
    char difference[256] = {0};
    okay = okay && object_view_open(&view, (const uint8_t*)bytes.pointer, bytes.length, true, difference, sizeof(difference));
    bool code = false;
    bool symbol = false;
    for (uint64_t i = 0; okay && i < view.section_count; i += 1)
    {
        const char* name = object_view_section_name(&view, i);
        if (name != 0 && strcmp(name, ".text") == 0)
        {
            const Elf64_Shdr* section = &view.sections[i];
            code = section->sh_size == sizeof(expected) && memcmp(bytes.pointer + section->sh_offset, expected, sizeof(expected)) == 0;
        }
    }
    for (uint64_t i = 0; okay && i < view.symbol_count; i += 1)
    {
        const char* name = object_view_symbol_name(&view, i);
        symbol |= name != 0 && strcmp(name, "foo$bar") == 0 && view.symbols[i].st_value == 5 && view.symbols[i].st_shndx != SHN_UNDEF;
    }
    asm_test_check(test, okay && code && symbol, "-E dollar spacing: GNU as macro arguments, bytes and symbol", difference);
    unlink(input);
    unlink(printed);
    unlink(object);
    arena_release(&files);
}

static void asm_test_preprocessed(AsmTest* test, const char* directory)
{
    char input[PATH_MAX];
    snprintf(input, sizeof(input), "%s/dollars.S", directory);
    Arena files = arena_reserve(1ull << 28);
    const uint32_t capacity = 1u << 20;
    char* text = arena_push(&files, capacity, 1);
    bool okay = text != 0;
    if (okay)
    {
        uint32_t length = snprintf(text, capacity, "#define X 7\n#define IMM(x) $ ## x\n#define REG(x) %% ## x\nmovl IMM(X), REG(eax)\nret #");
        for (uint32_t i = 0; i < 20000; i += 1)
        {
            length += snprintf(text + length, capacity - length, " 1$e+5");
        }
        length += snprintf(text + length, capacity - length, "\n");
        okay = length < capacity && object_write_file(input, (const uint8_t*)text, length) == OBJECT_ERROR_NONE;
    }
    static const uint8_t expected[] = {0xb8, 0x07, 0x00, 0x00, 0x00, 0xc3};
    char* arguments[] = {input};
    PPOptions options = {0};
    const char* path = 0;
    const char* output = 0;
    bool markers = false;
    String8 source = {0};
    bool assembled = okay && pp_parse_options(1, arguments, &options, &files, &path, &output, &markers);
    assembled = assembled && asm_preprocess_file(input, options, &files, &source);
    const AsmResult result = assembled ? asm_assemble(source, test->index, (AsmOptions){0}, &files) : (AsmResult){.error = "preprocessing failed"};
    assembled = result.error == 0 && result.link.atoms.count == 2 && result.link.atoms.size[1] == sizeof(expected) && memcmp(result.link.atoms.bytes[1], expected, sizeof(expected)) == 0;
    asm_test_check(test, assembled, ".S pastes and '$' splits as assembler-with-cpp has them", result.error);
    unlink(input);
    arena_release(&files);
}

#include "assembler_compat_test.c"
#include "assembler_corpus_test.c"
#include "assembler_programs_test.c"
#include "assembler_round_trip_test.c"

// A late fill of slot zero shadows an indexed spelling. Earlier file rows keep their original directory numbers.
static void asm_test_line_directories(AsmTest* test)
{
    const String8 file = BUSTER_S8("unit.c");
    const String8 missing = {0};
    for (uint32_t implicit = 0; implicit < 2; implicit += 1)
    {
        uint8_t storage[8192];
        memset(storage, 0xa5, sizeof(storage));
        Arena arena = {.base = storage, .capacity = sizeof(storage)};
        AsmParser parser = {.arena = &arena, .instruction_capacity = 40, .line_dwarf5 = true};
        char names[17][8];
        bool okay = asm_line_tables(&parser, 0);
        if (okay)
        {
            asm_line_slot(&parser, 0, 1, missing, file, 0);
            asm_line_slot(&parser, 0, 1, BUSTER_S8("hidden"), file, 0);
            okay = parser.line_directory_count == 0;
            for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(names); i += 1)
            {
                const int length = snprintf(names[i], sizeof(names[i]), "d%02u//", i);
                asm_line_slot(&parser, 0, i + 2, (String8){.pointer = names[i], .length = length}, file, 0);
            }
            asm_line_slot(&parser, 0, 19, missing, BUSTER_S8("d07//alias.c"), 0);
            okay = okay && parser.line_directory_count == 18 && parser.line_directories[0].pointer == 0 && parser.line_files[19].directory == 8;
            if (implicit)
            {
                asm_line_slot(&parser, 0, 1, missing, BUSTER_S8("d07//unit.c"), 0);
            }
            else
            {
                asm_line_slot(&parser, 0, 1, BUSTER_S8("d07/"), file, 0);
            }
            asm_line_slot(&parser, 0, 0, BUSTER_S8("d07//"), BUSTER_S8("root.c"), 0);
            for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(names); i += 1)
            {
                asm_line_slot(&parser, 0, i + 20, (String8){.pointer = names[i], .length = sizeof("d00//") - 1}, file, 0);
                okay = okay && parser.line_files[i + 2].directory == i + 1 && parser.line_files[i + 20].directory == (i == 7 ? 0 : i + 1);
            }
            okay = okay && parser.result.error == 0 && parser.line_directory_count == 18 && parser.line_files[0].directory == 0 && asm_line_same(parser.line_directories[0], BUSTER_S8("d07/"));
        }
        asm_test_check(test, okay, "directory aliases across growth and a late slot-zero fill", parser.result.error);
    }
}

static void asm_test_signed_division(AsmTest* test, const char* directory, bool cross_check)
{
    static const char* const paths[] =
    {
        "tests/assembler/signed-division.s",
        "tests/assembler/signed-division-minimum.s",
    };
    Arena files = arena_reserve(65536);
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(paths); i += 1)
    {
        files.length = 0;
        const String8 source = object_test_read_file(&files, paths[i]);
        asm_test_check(test, source.pointer != 0, "read signed division fixture", paths[i]);
        if (source.pointer != 0)
        {
            const AsmResult result = asm_test_pair(test, source, 1, X86_ARCH_BASELINE);
            // .data is atom 2; each pair is the expression followed by an independently recorded literal.
            const bool paired = result.error == 0 && result.link.atoms.count > 2 && result.link.atoms.size[2] != 0 && result.link.atoms.size[2] % 16 == 0;
            asm_test_check(test, paired, "signed division fixture contains complete result pairs", paths[i]);
            for (uint64_t at = 0; paired && at < result.link.atoms.size[2]; at += 16)
            {
                const uint8_t* bytes = result.link.atoms.bytes[2] + at;
                char detail[256];
                snprintf(detail, sizeof(detail), "%s: pair %llu", paths[i], (unsigned long long)(at / 16 + 1));
                asm_test_check(test, memcmp(bytes, bytes + 8, 8) == 0, "signed division/remainder matches recorded result", detail);
            }
            if (cross_check)
            {
                asm_test_oracle(test, source.pointer, directory, X86_ARCH_BASELINE);
            }
        }
    }
    // Generate both operators with literal, computed and overflowed zero divisors. The last must retain the
    // earlier expression-overflow error rather than reach an undefined host division after narrowing the divisor.
    static const char* const zero[] =
    {
        "0",
        "7 - 7",
        "0xffffffffffffffff + 1",
    };
    for (uint32_t op = 0; op < 2; op += 1)
    {
        for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(zero); i += 1)
        {
            char text[128];
            const int length = snprintf(text, sizeof(text), ".quad 1 %c (%s)\n", op == 0 ? '/' : '%', zero[i]);
            const AsmResult result = asm_test_pair(test, (String8){.pointer = text, .length = (uint64_t)length}, 0, X86_ARCH_BASELINE);
            const char* expected = i + 1 == BUSTER_ARRAY_LENGTH(zero) ? "expression overflow" : "division by zero";
            asm_test_check(test, result.error != 0 && strcmp(result.error, expected) == 0, "division/remainder keeps zero and overflow diagnostics", text);
        }
    }
    arena_release(&files);
}

static int run_assembler_tests(int count, char** arguments)
{
    const bool epoch = oracle_epoch_begin();
    uint64_t seed = 1;
    uint32_t fuzz = 2000;
    bool cross_check = false;
    bool keep = false;
    bool valid = true;
    for (int i = 0; i < count; i += 1)
    {
        if (strcmp(arguments[i], "--cross-check") == 0)
        {
            cross_check = true;
        }
        else if (strcmp(arguments[i], "--keep") == 0)
        {
            keep = true;
        }
        else if (strcmp(arguments[i], "--seed") == 0 && i + 1 < count)
        {
            seed = strtoull(arguments[++i], 0, 10);
        }
        else if (strcmp(arguments[i], "--fuzz") == 0 && i + 1 < count)
        {
            fuzz = strtoul(arguments[++i], 0, 10);
        }
        else
        {
            valid = false;
        }
    }
    Arena arena = arena_reserve(1ull << 30);
    AsmTest test =
        {
            .index = BUSTER_ARENA_PUSH_ARRAY(&arena, X86MatchIndex, 1),
            .scalar = arena_reserve(1ull << 30),
            .vector = arena_reserve(1ull << 30),
    };
    valid = valid && test.index != 0 && x86_encoder_initialize() && x86_semantics_initialize();
    if (valid)
    {
        const X86Target baseline = {0};
        x86_match_initialize(test.index, &baseline);
        test.digest = 0xcbf29ce484222325ull;
        test.digesting = true;
        asm_test_targets(&test);
        Arena tiny = arena_reserve(4096);
        tiny.length = 16;
        char oversized[1024];
        memset(oversized, ' ', sizeof(oversized));
        const AsmResult exhausted = asm_assemble((String8){.pointer = oversized, .length = sizeof(oversized)}, test.index, (AsmOptions){0}, &tiny);
        asm_test_check(&test, exhausted.error != 0 && exhausted.link.atoms.count == 0 && tiny.length == 16, "arena failure rolls back the component", 0);
        arena_release(&tiny);
        static const char* const good[] =
            {
                "",
                ".intel_syntax noprefix\nret\n",
                ".intel_syntax noprefix\nmov rax, 200\nadd rax,200\nmov rax,0x80000000\nmov rax,0xffffffff\nmov rax,0xffffffffffffffff\n",
                ".intel_syntax noprefix\nmov ah, bl\nmov r8, [r12+r9*4-129]\nmov eax,dword ptr fs:[8]\n",
                ".intel_syntax noprefix\n1: inc eax\njne 1b\njmp 2f\n.zero 140\n.balign 32,0\n2: ret\n",
                ".intel_syntax noprefix\nf: jmp done\n.zero 120\njmp f\n.zero 20\n.p2align 5,0,31\ndone: ret\n",
                ".intel_syntax noprefix\n.equ amount, 200\n.set n, 3\nadd eax,amount\n.byte n\n.set n,4\n.byte n\n",
                ".quad x\n.equ x,1\n",
                ".text\nf: movq %rdi, %rax\naddq $200,%rax\nmovl 4(%rdi,%rcx,4),%edx\nret\n.size f,.-f\n",
                "shlq %cl,%rax\nshrdq %cl,%rbx,%rax\n",
                "pushw $200\npushq $200\nretq\n",
                ".data\n.byte ~0,~1,~0+256\n.long -1|0,~0&0xffffffff\n.quad ~0xffffffffffffffff\n",
                ".intel_syntax noprefix\n.Lasm.1.1: nop\n1: jmp 1b\n",
                ".intel_syntax noprefix\nmov eax,1\n.att_syntax prefix\naddl $2,%eax\n.intel_syntax noprefix\nret\n",
                ".data\n.local a\n.type a,@object\na: .byte 255,-128\n.word 65535\n.long ext+7\n.quad ext-8\n.size a, .-a\n.bss\n.zero 32\n",
                ".section .rodata,\"a\",@progbits\na: .ascii \"hello\",\" world\"\n.asciz \"\\101\\n\"\n",
                ".intel_syntax noprefix\naddps xmm0,xmm1\nmovdqu xmm2,xmmword ptr [rax]\n",
                ".intel_syntax noprefix\nvaddps ymm1,ymm2,ymm3\nvzeroupper\n",
                ".intel_syntax noprefix\nvaddps zmm1{k2}{z},zmm2,zmm3\nvaddps zmm1,zmm2,dword ptr [rax]{1to16}\n",
        };
        for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(good); i += 1)
        {
            asm_test_pair(&test, (String8){.pointer = (char*)good[i], .length = strlen(good[i])}, 1, X86_ARCH_V4);
        }
        // Use an eligible target for malformed mask operands, so a missing ISA cannot hide a grammar/width defect.
        static const char* const bad_masks[] =
        {
            ".intel_syntax noprefix\nkmovq k8,rax\n",
            ".intel_syntax noprefix\nkmovq k01,rax\n",
            ".intel_syntax noprefix\nkmovq k0,eax\n",
            ".intel_syntax noprefix\nkmovw k0,ax\n",
            ".intel_syntax noprefix\nkmovq k0,dword ptr [rax]\n",
            ".intel_syntax noprefix\nkmovb k0,rax\n",
            ".intel_syntax noprefix\nkmovd k0,word ptr [rax]\n",
            "kmovq %k8,%rax\n",
        };
        for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(bad_masks); i += 1)
        {
            asm_test_pair(&test, (String8){.pointer = (char*)bad_masks[i], .length = strlen(bad_masks[i])}, 0, X86_ARCH_V4);
        }
        static const char* const bad[] =
            {
                "!",
                ".unknown\n",
                ".intel_syntax noprefix\nmov [rax], 1\n",
                ".globl 1\n",
                "retw\n",
                "callw external\n",
                "pushl $1\n",
                ".intel_syntax noprefix\ncall dword ptr [rax]\n",
                ".intel_syntax noprefix\njmp 200\n",
                ".intel_syntax noprefix\ncall 200\n",
                "jmp 200\n",
                ".set destination,200\ncall destination\n",
                ".local .\n",
                ".intel_syntax noprefix\nmov ah, r8b\n",
                ".intel_syntax noprefix\nmov eax, [rax+rsp*2]\n",
                ".intel_syntax noprefix\nadd rax,0x80000000\n",
                ".intel_syntax noprefix\nadd al,256\n",
                "f: nop\nf: ret\n",
                ".intel_syntax noprefix\njmp 1b\n",
                ".intel_syntax noprefix\njmp 1f\n",
                ".intel_syntax noprefix\nloop end\n.zero 130\nend: ret\n",
                ".intel_syntax noprefix\nloop external\n",
                ".quad a-b\n",
                ".byte external\n",
                ".long 4294967296\n",
                ".quad 18446744073709551616\n",
                ".quad 18446744073709551615+1\n",
                ".quad 1/0\n",
                ".bss\n.byte 1\n",
                ".zero -1\n",
                ".balign 3\n",
                ".intel_syntax noprefix\nmov rax,[rax-rcx]\n",
                ".intel_syntax noprefix\nmov rax,[rip+rax]\n",
                ".intel_syntax noprefix\nvaddps ymm0,ymm1,ymm2\n",
                ".intel_syntax noprefix\nmov eax,1,\n",
                ".ascii \"unterminated\n",
                "/*unterminated",
                "leal (%rdi),%rax\n",
                "pushw %eax\n",
                ".intel_syntax noprefix\ncall dword ptr callback\n",
                ".intel_syntax noprefix\nmov eax,[rax-4*rbx]\n",
                ".data\nfirst: .byte 1\n.zero 200000000\n.byte 2\n.zero 200000000\n",
                ".intel_syntax noprefix\nmov eax,[rax + -rsi]\n",
                ".intel_syntax noprefix\nmov eax,[rax + - -rsi]\n",
                ".intel_syntax noprefix\n.quad rsi\n",
                ".intel_syntax noprefix\nmov rax,offset rsi\n",
                ".intel_syntax noprefix\nmov eax,dword ptr eax\n",
                ".intel_syntax noprefix\ncall qword ptr rax\n",
                ".intel_syntax noprefix\nmov eax,fs:rax\n",
                ".intel_syntax noprefix\n.quad RAX\n",
                ".intel_syntax noprefix\nvaddps zmm1{k01},zmm2,zmm3\n",
        };
        for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(bad); i += 1)
        {
            asm_test_pair(&test, (String8){.pointer = (char*)bad[i], .length = strlen(bad[i])}, 0, 0);
        }
        // The defects #227's review found (#235), each also compared with GNU as by --cross-check.
        static const char* const reviewed[] =
            {
                ".intel_syntax noprefix\ncall qword ptr callback\njmp qword ptr callback\ncall qword ptr [rax]\n.data\ncallback: .quad external\n",
                ".data\nstart: .long .-start\n.quad ., .\n.long 1f - .\n.byte 0\n1:\n",
                "pushq $external\npush $external+8\n.intel_syntax noprefix\npush offset external\n",
                ".data\nd: .byte 1\n.p2align 2,0,0\n.byte 2\n.balign 8,0,0\n.byte 3\n",
                "f: leaq (%rdi),%rax\nleal 4(%rdi,%rsi,2),%eax\nleaw 8(%rdi),%ax\nlea (%rdi),%rax\n",
                "t: jnb t\njnl t\nsal %cl,%rax\nsalq $2,%rax\njnz t\n",
                "f: pushw %ax\npushw (%rax)\npushw $200\npopw %ax\npush %ax\n",
                ".intel_syntax noprefix\nf: mov eax,dword ptr [rdi+4*rsi]\nlea rax,[8*rcx+rdx+16]\nmov ecx,dword ptr [rbx+2*r12-4]\nmov eax,dword ptr [rax+-8]\nmov eax,dword ptr [rax - -8]\nmov eax,dword ptr [rax+4*-2]\n",
                ".intel_syntax prefix\nf: mov %eax,dword ptr [%rdi+4*%rsi]\n",
                ".intel_syntax noprefix\nf: mov eax,[rax + +rsi]\nmov eax,[rax + +rsi*4]\nmov eax,[+rsi]\nmov eax,[rax + rsi + +8]\n",
                "f: .quad rsi\nmovq rax,%rcx\n.intel_syntax prefix\nmov %eax,dword ptr rsi\n",
                ".intel_syntax noprefix\nf: mov rax,r08\nmov rax,xmm00\nmov rcx,r08d\n.quad r08, k00, xmm00\n",
                ".intel_syntax noprefix\nf: mov rax,RAX\nmov eax,[RSI]\nadd rax,R8\nmov rax,Rax\nmov ecx,R10D\n.att_syntax prefix\nmovq %RAX,%RCX\n",
        };
        for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(reviewed); i += 1)
        {
            asm_test_pair(&test, (String8){.pointer = (char*)reviewed[i], .length = strlen(reviewed[i])}, 1, 0);
        }
        static const uint8_t indirect[] = {0xff, 0x14, 0x25, 0, 0, 0, 0, 0xff, 0x24, 0x25, 0, 0, 0, 0};
        asm_test_bytes(&test, ".intel_syntax noprefix\ncall qword ptr callback\njmp qword ptr callback\n.data\ncallback: .quad 0\n", 1, indirect, sizeof(indirect), "an explicit memory width makes a branch indirect");
        static const uint8_t grouped_displacement[] = {0x66, 0x89, 0x44, 0x17, 0xfd};
        asm_test_bytes(&test, "mov %ax,(-1-2)(%rdi,%rdx)\n", 1, grouped_displacement, sizeof(grouped_displacement), "a parenthesized displacement keeps its arithmetic before the address tuple");
        static const uint8_t dots[] = {0, 0, 0, 0, 4, 0, 0, 0};
        asm_test_bytes(&test, ".data\nstart: .long .-start, .-start\n", 2, dots, sizeof(dots), "'.' in data is the address of its own datum");
        static const uint8_t unlimited[] = {1, 0, 0, 0, 2};
        asm_test_bytes(&test, ".data\n.byte 1\n.p2align 2,0,0\n.byte 2\n", 2, unlimited, sizeof(unlimited), "an alignment maximum of 0 is no maximum");
        static const uint8_t after_instruction[] = {0x90, 0x0f, 0x1f, 0x00, 0xc3};
        asm_test_bytes(&test, "nop\n.p2align 2\nret\n", 1, after_instruction, sizeof(after_instruction), "code padding is GNU as's NOPs");
        static const uint8_t after_data[] = {0x01, 0x90, 0x66, 0x0f, 0x1f, 0x44, 0x00, 0x00, 0xc3};
        asm_test_bytes(&test, ".byte 1\n.p2align 3\nret\n", 1, after_data, sizeof(after_data), "code padding after data starts with a nop");
        // .pushsection/.popsection and .previous switch sections and return; .nops writes GNU as's NOPs; .skip and .space
        // fill, with a byte of their own.
        static const uint8_t switched_text[] = {0x90, 0x91};
        static const uint8_t switched_data[] = {1};
        asm_test_bytes(&test, "before: .byte 0x90\n.pushsection .data\ndata: .byte 1\n.popsection\n.after: .byte 0x91\n", 1, switched_text, sizeof(switched_text),
                       "a pushed section returns to the text");
        asm_test_bytes(&test, "before: .byte 0x90\n.pushsection .data\ndata: .byte 1\n.popsection\n.after: .byte 0x91\n", 2, switched_data, sizeof(switched_data),
                       "a pushed section's data");
        static const uint8_t previous_text[] = {3};
        static const uint8_t previous_rodata[] = {2};
        asm_test_bytes(&test, ".section .rodata\n.byte 2\n.previous\n.byte 3\n", 1, previous_text, sizeof(previous_text), ".previous returns to the text");
        asm_test_bytes(&test, ".section .rodata\n.byte 2\n.previous\n.byte 3\n", 2, previous_rodata, sizeof(previous_rodata), ".previous's other section");
        static const uint8_t nops_bytes[] = {0x90, 0x0f, 0x1f, 0x44, 0x00, 0x00, 0xc3};
        asm_test_bytes(&test, "nop\n.nops 5\nret\n", 1, nops_bytes, sizeof(nops_bytes), ".nops writes GNU as's NOPs");
        static const uint8_t skip_bytes[] = {0, 0, 0, 7, 7, 7, 7, 7};
        asm_test_bytes(&test, ".data\n.skip 3\n.skip 2, 7\n.space 3, 7\n", 2, skip_bytes, sizeof(skip_bytes), ".skip and .space fill");
        static const uint8_t skip_nops[] = {0x90, 0x90, 0x90, 0x90, 0xc3};
        asm_test_bytes(&test, "nop\n.skip 3, 0x90\nret\n", 1, skip_nops, sizeof(skip_nops), ".skip writes its fill byte, not multi-byte NOPs");
        static const uint8_t nested_data[] = {1, 3};
        static const uint8_t nested_rodata[] = {2};
        asm_test_bytes(&test, "nop\n.pushsection .data\n.byte 1\n.pushsection .rodata\n.byte 2\n.popsection\n.byte 3\n.popsection\nnop\n", 2, nested_data,
                       sizeof(nested_data), "nested pushed sections return in order");
        asm_test_bytes(&test, "nop\n.pushsection .data\n.byte 1\n.pushsection .rodata\n.byte 2\n.popsection\n.byte 3\n.popsection\nnop\n", 3, nested_rodata,
                       sizeof(nested_rodata), "a nested pushed section's data");
        static const uint8_t zero_padded[] = {7, 0, 0, 0, 0, 0, 0, 0};
        asm_test_bytes(&test, ".intel_syntax noprefix\n.equ r08,7\n.data\n.quad r08\n", 2, zero_padded, sizeof(zero_padded), "a zero-padded register number is a symbol's name, as in GNU as");
        static const uint8_t plus_register[] = {0x8b, 0x04, 0x30};
        asm_test_bytes(&test, ".intel_syntax noprefix\n.equ rsi,8\nmov eax,[rax + +rsi]\n", 1, plus_register, sizeof(plus_register), "a register after a unary plus is the register, not a symbol of its name");
        const AsmResult pushed = asm_test_pair(&test, BUSTER_S8("push $external\n"), 1, 0);
        asm_test_check(&test, pushed.error == 0 && pushed.link.fixups.count == 2 && pushed.link.fixups.kind[1] == BUSTER_LINK_FIXUP_ABS32S, "PUSH's sign-extended imm32 relocates as 32S", pushed.error);
        // A 32-bit address's absolute disp32 (#2339): GNU as's R_X86_64_32 for a `.s` file, clang's 32S for a C unit's
        // assembly (AsmOptions.integrated).
        const AsmResult narrow = asm_test_pair(&test, BUSTER_S8("movl x(,%eax,8), %ecx\n"), 1, 0);
        asm_test_check(&test, narrow.error == 0 && narrow.link.fixups.count == 2 && narrow.link.fixups.kind[1] == BUSTER_LINK_FIXUP_ABS32,
                       "a 32-bit address's disp32 relocates as GNU as's 32", narrow.error);
        const AsmResult integrated = asm_assemble(BUSTER_S8("movl x(,%eax,8), %ecx\n"), test.index, (AsmOptions){ .integrated = true }, &test.vector);
        asm_test_check(&test, integrated.error == 0 && integrated.link.fixups.count == 2 && integrated.link.fixups.kind[1] == BUSTER_LINK_FIXUP_ABS32S,
                       "a C unit's 32-bit address's disp32 relocates as clang's 32S", integrated.error);
        // Names of 64 bytes and more, which the lexer's 64-byte scan (asm_word_length) reads whole: a '.' and a '9' past the
        // first 64 of a label's bytes, at every distance from the start of a load, keep it one token. A label cut there
        // wouldn't assemble, or would give another difference than 3.
        for (uint32_t pad = 0; pad < 64; pad += 1)
        {
            char long_name[160];
            char long_source[512];
            memset(long_name, 'a', 100);
            long_name[70] = '.';
            long_name[80] = '9';
            long_name[99] = '0' + pad % 10;
            long_name[100] = 0;
            const int long_length = snprintf(long_source, sizeof(long_source), "%*s.data\nstart:\n.byte 1,2,3\n%s:\n.byte %s-start\n", (int)pad, "", long_name, long_name);
            const AsmResult named = asm_assemble((String8){.pointer = long_source, .length = (uint64_t)long_length}, test.index, (AsmOptions){0}, &test.vector);
            static const uint8_t difference[] = {1, 2, 3, 3};
            bool found = false;
            for (uint32_t a = 1; named.error == 0 && a < named.link.atoms.count; a += 1)
            {
                found |= named.link.atoms.size[a] == sizeof(difference) && memcmp(named.link.atoms.bytes[a], difference, sizeof(difference)) == 0;
            }
            asm_test_check(&test, found, "a label of 100 bytes with '.' and '9' past its first 64 is one name", named.error);
        }
        // The lexer's string and comment scans at their edges (asm_scan_string, asm_scan_block_comment), which read from the
        // lexer's block, wherever that starts: each case is swept across every offset of a block. A run of backslashes
        // escapes its last when odd, as a "\\" pair before the quote must not: runs of 1 to 4, and of 63 to 66 that span
        // two blocks, end at every offset. And "/*/" opens a comment that only the "*/" after it closes, not its own
        // '*' and the '/' after it, though its '/' be the block's last byte.
        {
            static const uint32_t runs[] = { 1, 2, 3, 4, 63, 64, 65, 66 };
            char edge[512];
            uint8_t expected[256];
            uint32_t strings_wrong = 0;
            for (uint32_t letters = 0; letters < 140; letters += 1)
            {
                for (uint32_t r = 0; r < BUSTER_ARRAY_LENGTH(runs); r += 1)
                {
                    const uint32_t run = runs[r];
                    uint32_t length = (uint32_t)snprintf(edge, sizeof(edge), ".data\n.ascii \"");
                    uint32_t count = 0;
                    for (uint32_t k = 0; k < letters; k += 1)
                    {
                        edge[length++] = 'a';
                        expected[count++] = 'a';
                    }
                    for (uint32_t k = 0; k < run; k += 1)
                    {
                        edge[length++] = '\\';
                    }
                    for (uint32_t k = 0; k < run / 2; k += 1)
                    {
                        expected[count++] = '\\';
                    }
                    // An odd run escapes the quote, which a 'B' and a quote of its own then follow.
                    edge[length++] = '"';
                    if (run % 2 != 0)
                    {
                        expected[count++] = '"';
                        expected[count++] = 'B';
                        edge[length++] = 'B';
                        edge[length++] = '"';
                    }
                    edge[length++] = '\n';
                    const AsmResult string = asm_assemble((String8){.pointer = edge, .length = length}, test.index, (AsmOptions){0}, &test.vector);
                    bool found = false;
                    for (uint32_t a = 1; string.error == 0 && a < string.link.atoms.count; a += 1)
                    {
                        found |= string.link.atoms.size[a] == count && memcmp(string.link.atoms.bytes[a], expected, count) == 0;
                    }
                    strings_wrong += !found;
                }
            }
            asm_test_check(&test, strings_wrong == 0, "a string's backslash runs escape by their parity at every offset of the lexer's block", 0);
            uint32_t comments_wrong = 0;
            for (uint32_t spaces = 0; spaces < 141; spaces += 1)
            {
                uint32_t length = (uint32_t)snprintf(edge, sizeof(edge), ".text\n");
                memset(edge + length, ' ', spaces);
                length += spaces;
                const uint32_t open = length;
                length += (uint32_t)snprintf(edge + length, sizeof(edge) - length, "/*/ nop */ ret\n");
                const AsmResult closed = asm_assemble((String8){.pointer = edge, .length = length}, test.index, (AsmOptions){0}, &test.vector);
                comments_wrong += !(closed.error == 0 && closed.link.atoms.count == 2 && closed.link.atoms.size[1] == 1 && closed.link.atoms.bytes[1][0] == 0xc3);
                const AsmResult unterminated = asm_assemble((String8){.pointer = edge, .length = open + 3}, test.index, (AsmOptions){0}, &test.vector);
                comments_wrong += !(unterminated.error != 0 && strcmp(unterminated.error, "unterminated block comment") == 0 && unterminated.location == open);
            }
            asm_test_check(&test, comments_wrong == 0, "\"/*/\" leaves its comment open, closed or not, at every offset of the lexer's block", 0);
        }
        // A section past the 256 MiB layout limit, by fills of 128, 128 and 4 MiB between two labels: the first addresses
        // (asm_relax_first) name the fill that crosses it, the third.
        static const char oversized_section[] = ".data\nbefore:\n.zero 0x8000000\n.zero 0x8000000\n.zero 0x400000\nafter:\n.quad after-before\n";
        const AsmResult oversized_layout = asm_assemble(BUSTER_S8(oversized_section), test.index, (AsmOptions){0}, &test.vector);
        const char* const crossing = strstr(oversized_section, ".zero 0x400000");
        asm_test_check(&test, oversized_layout.error != 0 && strcmp(oversized_layout.error, "section exceeds the 256 MiB layout limit") == 0 &&
                                  oversized_layout.location == (uint32_t)(crossing - oversized_section),
                       "a section past 256 MiB fails at the fill that crosses the limit", oversized_layout.error);
        // A unit's entry atom and code, its first control flow, and its absolute symbols (#812): the C checker's planner
        // uses them to decide whether a template calls nothing, refuses a helper's early return and shares `.set`.
        const AsmResult alignment_only = asm_test_pair(&test, BUSTER_S8(".p2align 4\n"), 1, 0);
        asm_test_check(&test, alignment_only.error == 0 && alignment_only.entry_atom != 0 && !alignment_only.entry_code,
                       "an alignment-only unit has an entry atom and no code", alignment_only.error);
        const AsmResult instruction_only = asm_test_pair(&test, BUSTER_S8("nop\n"), 1, 0);
        asm_test_check(&test, instruction_only.error == 0 && instruction_only.entry_code, "an instruction is code", instruction_only.error);
        const AsmResult return_first = asm_test_pair(&test, BUSTER_S8(".p2align 4\nret\n"), 1, 0);
        asm_test_check(&test, return_first.error == 0 && return_first.entry_code && return_first.ret_first, "a first return is ret_first", return_first.error);
        const AsmResult branch_first = asm_test_pair(&test, BUSTER_S8("jmp 1f\nret\n1:\n"), 1, 0);
        asm_test_check(&test, branch_first.error == 0 && !branch_first.ret_first, "a branch first makes a later return a snippet's", branch_first.error);
        const AsmResult absolute = asm_test_pair(&test, BUSTER_S8(".set x, 7\n"), 1, 0);
        asm_test_check(&test, absolute.error == 0 && absolute.absolute_count == 1 && absolute.absolutes[0].name.length == 1 &&
                                  absolute.absolutes[0].value == 7 && absolute.link.symbols.count == 1,
                       "an absolute symbol is recorded, not linked", absolute.error);
        // An exported absolute (#5042): a Link symbol of SHN_ABS with its binding, visibility, size and value.
        const AsmResult exported = asm_test_pair(&test, BUSTER_S8(".globl gx\n.set gx, 0x1234\n.weak wx\n.set wx, 7\n.hidden hx\n.set hx, 8\n.globl szx\n.set szx, 9\n.size szx, 3\n"), 1, 0);
        {
            bool gx = false, wx = false, hx = false, szx = false;
            for (SymbolId s = 1; s < exported.link.symbols.count; s += 1)
            {
                const NameId n = exported.link.symbols.name[s];
                if (n == 0 || exported.link.symbols.source[s] != BUSTER_LINK_SOURCE_ABSOLUTE)
                {
                    continue;
                }
                const String8 text = { .pointer = (char*)exported.link.names.bytes[n], .length = exported.link.names.length[n] };
                const uint8_t flags = exported.link.symbols.flags[s];
                gx = gx || (text.length == 2 && memcmp(text.pointer, "gx", 2) == 0 && exported.link.symbols.value[s] == 0x1234 &&
                            (flags & BUSTER_LINK_SYMBOL_BINDING) == BUSTER_LINK_SYMBOL_GLOBAL);
                wx = wx || (text.length == 2 && memcmp(text.pointer, "wx", 2) == 0 && exported.link.symbols.value[s] == 7 &&
                            (flags & BUSTER_LINK_SYMBOL_BINDING) == BUSTER_LINK_SYMBOL_WEAK);
                hx = hx || (text.length == 2 && memcmp(text.pointer, "hx", 2) == 0 && exported.link.symbols.value[s] == 8 &&
                            (flags & BUSTER_LINK_SYMBOL_BINDING) == BUSTER_LINK_SYMBOL_LOCAL &&
                            (flags & BUSTER_LINK_SYMBOL_VISIBILITY) == BUSTER_LINK_SYMBOL_HIDDEN);
                szx = szx || (text.length == 3 && memcmp(text.pointer, "szx", 3) == 0 && exported.link.symbols.value[s] == 9 &&
                              exported.link.symbols.size[s] == 3);
            }
            asm_test_check(&test, exported.error == 0 && gx && wx && hx && szx,
                           "exported absolute symbols link with binding, visibility, size and value", exported.error);
        }
        // A constant used before its .set (#5042) folds to its value in the instruction.
        const AsmResult forward = asm_test_pair(&test, BUSTER_S8(".text\nget: movl $BIG, %eax\nret\n.set BIG, 0x1234\n"), 1, 0);
        {
            const uint8_t* bytes = forward.entry_atom != 0 ? forward.link.atoms.bytes[forward.entry_atom] : 0;
            asm_test_check(&test, forward.error == 0 && bytes != 0 && bytes[0] == 0xb8 && bytes[1] == 0x34 && bytes[2] == 0x12 && bytes[3] == 0 &&
                                      bytes[4] == 0,
                           "a forward constant folds into its use", forward.error);
        }
        asm_test_check(&test, asm_test_pair(&test, BUSTER_S8(".pushsection .note.GNU-stack,\"\",@progbits\n.text\nnop\n"), 1, 0).error == 0,
                       "a pushed non-executable-stack note is the writer's", 0);
        const AsmResult hidden = asm_test_pair(&test, BUSTER_S8(".hidden h\nh: nop\n"), 1, 0);
        asm_test_check(&test, hidden.error == 0 && hidden.link.symbols.count == 2 &&
                                  (hidden.link.symbols.flags[1] & BUSTER_LINK_SYMBOL_VISIBILITY) == BUSTER_LINK_SYMBOL_HIDDEN,
                       "a hidden label keeps its visibility", hidden.error);
        const uint32_t padding_capacity = 64u << 10;
        char* padding_text = arena_push(&arena, padding_capacity, 1);
        const String8 padding = padding_text != 0 ? asm_test_padding_source(padding_text, padding_capacity) : (String8){0};
        asm_test_check(&test, padding.length != 0, "padding source", 0);
        asm_test_pair(&test, padding, 1, 0);
        static const int64_t boundaries[] = {-129, -128, 127, 128, 200, 255, 256, INT32_MIN, INT32_MAX};
        for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(boundaries); i += 1)
        {
            char source[256];
            const int length = snprintf(source, sizeof(source), ".intel_syntax noprefix\nmov rax,%lld\nadd rax,%lld\ncmp rax,%lld\nret\n", (long long)boundaries[i], (long long)boundaries[i], (long long)boundaries[i]);
            asm_test_pair(&test, (String8){.pointer = source, .length = length}, 1, 0);
        }
        uint64_t random = seed != 0 ? seed : 1;
        uint64_t matcher_random = random;
        asm_test_matcher(&test, &matcher_random);
        uint64_t round_trip_random = random;
        asm_round_trip(&test, &round_trip_random, BUSTER_ASM_ROUND_TRIP_VARIANTS, 0, 0, 0, 0);
        asm_round_trip_fixtures(&test, 0, false);
        asm_test_registers(&test);
        asm_test_register_diagnostics(&test);
        asm_test_numbers(&test);
        asm_test_code(&test);
        asm_test_valid_batches(&test, &random);
        static const char alphabet[] = "abcdefghijklmnopqrstuvwxyz0123456789.,:;[](){}%$@+-*/<>=&|~!^\\\"# \n\t";
        for (uint32_t i = 0; i < fuzz; i += 1)
        {
            char source[512];
            const uint32_t length = asm_test_random(&random) % sizeof(source);
            for (uint32_t j = 0; j < length; j += 1)
            {
                const uint64_t value = asm_test_random(&random);
                source[j] = i % 11 == 0 ? value & 255 : alphabet[value % (sizeof(alphabet) - 1)];
            }
            asm_test_pair(&test, (String8){.pointer = source, .length = length}, -1, X86_ARCH_V4);
        }
        asm_test_lex_guard(&test);
        test.digesting = false;
        uint64_t marks_random = random;
        asm_test_token_marks(&test, &marks_random);
        uint64_t cache_random = random;
        asm_test_register_cache(&test, &cache_random);
        asm_test_linked_section_names(&test);
        asm_test_line_directories(&test);
        if (seed == 1 && fuzz == 2000)
        {
            char detail[64];
            snprintf(detail, sizeof(detail), "0x%016llx", (unsigned long long)test.digest);
            asm_test_check(&test, test.digest == BUSTER_ASM_TEST_DIGEST, "the vector path's outputs give the recorded digest", detail);
        }
        char directory[] = "/tmp/buster-assembler-XXXXXX";
        if (mkdtemp(directory) != 0)
        {
            asm_test_print_callback(&test);
            asm_test_reader(&test, directory);
            asm_test_preprocessed(&test, directory);
            asm_test_compatibility(&test, directory, cross_check);
            asm_test_issue_fixtures(&test, directory, cross_check);
            asm_test_signed_division(&test, directory, cross_check);
            if (cross_check)
            {
                asm_test_oracle(&test, asm_test_function, directory, 0);
                uint64_t cross_random = random ^ 1134;
                asm_round_trip_cross_check(&test, directory, &cross_random);
                asm_round_trip_fixtures(&test, directory, true);
                asm_test_oracle(&test, ".intel_syntax noprefix\nfixture: test al,200\ntest ax,200\ntest eax,200\ntest rax,200\nnop dword ptr [rax]\n", directory, 0);
                // The unsigned spellings of sign-extended patterns, which #221's rule takes as GNU as does (the imm8 of
                // add eax, 0xffffffff is -1), beside the values next to them, which need the wider field.
                asm_test_oracle(&test, ".intel_syntax noprefix\nspellings: add eax,0xffffffff\nadd ecx,0xffffff80\nadd cx,0xffff\nadd cx,0xff80\n"
                                       "imul eax,ecx,0xffffffff\npush 0xffffffffffffffff\nand rax,0xffffffffffffff80\ncmp ecx,0xffffff7f\n"
                                       "mov rax,0xffffffff80000000\npushw 0xffc8\nadd rax,0xffffffffffffff80\nsub esi,0xffffff7f\ntest ecx,0xffffffff\n"
                                       "add dword ptr [rdi],0xfffffffe\n.att_syntax prefix\naddl $0xffffffff,%eax\npushw $0xff80\n", directory, 0);
                asm_test_oracle(&test, ".intel_syntax noprefix\n.text\nf: mov rax,200\nadd rax,200\nsub rcx,-129\nret\n.data\n.globl x\n.type x,@object\nx: .quad f+4, ext-8\n.size x,16\n", directory, 0);
                asm_test_oracle(&test, ".intel_syntax noprefix\nsimd:\nmov ah,bl\nmov r8,[r12+r9*4-129]\nmov eax,dword ptr fs:[8]\naddps xmm1,xmm2\nvaddps ymm1,ymm2,ymm3\nvaddps zmm1{k2}{z},zmm2,zmm3\nvaddps zmm1,zmm2,dword ptr [rax]{1to16}\n", directory, X86_ARCH_V4);
                asm_test_oracle(&test, ".intel_syntax noprefix\nf: jmp done\n.zero 120\njmp f\n.zero 20\n.p2align 5,0,31\ndone: ret\n.data\n.long external+7\n.quad f-8\n", directory, 0);
                asm_test_oracle(&test, ".text\nf: movq %rdi,%rax\naddq $200,%rax\nmovl 4(%rdi,%rcx,4),%edx\nshlq %cl,%rax\nshrdq %cl,%rbx,%rax\nret\n.size f,.-f\n", directory, 0);
                asm_test_oracle(&test, ".text\nf: pause\nlfence\nmfence\nsfence\nrdtsc\nrdtscp\n.intel_syntax noprefix\npause\nlfence\nmfence\nsfence\nrdtsc\nrdtscp\n", directory, X86_ARCH_ZNVER5);
                asm_test_oracle(&test, ".text\nf: rep nop\nrep; nop\n.intel_syntax noprefix\nrep nop\nrep; nop\n", directory, 0);
                asm_test_oracle(&test, asm_test_rep_scans, directory, X86_ARCH_BASELINE);
                asm_test_oracle(&test, ".text\nf: inb %dx,%al\ninw %dx,%ax\ninl %dx,%eax\noutb %al,%dx\noutw %ax,%dx\noutl %eax,%dx\ninb $0x60,%al\noutb %al,$0x80\nrep insb\nrep insw\nrep insl\nrep outsb\nrep outsw\nrep outsl\n.intel_syntax noprefix\nin al,dx\nin ax,dx\nin eax,dx\nout dx,al\nout dx,ax\nout dx,eax\nin al,0x60\nout 0x80,al\nrep insb\nrep insw\nrep insd\nrep outsb\nrep outsw\nrep outsd\n", directory, X86_ARCH_BASELINE);
                asm_test_oracle(&test, ".text\nf: rep ret\nrepz ret\nrep; ret\nrepz; ret\nrep retq\nrepz; retq\nrepne ret\nrepnz; ret\n", directory, X86_ARCH_ZNVER5);
                asm_test_oracle(&test, ".data\nexpr:\n.byte ~0,~1,~0+256\n.long -1|0,~0&0xffffffff\n.quad ~0xffffffffffffffff\n", directory, 0);
                // The processor-state instructions C's inline assembly reaches (#147).
                asm_test_oracle(&test, ".text\nstate: cpuid\nxgetbv\nxchgq %rbx,%rsi\nxchgq %rsi,%rbx\nxchgl %ecx,(%rdi)\nxchgb %al,%bl\n"
                                       "fnstcw (%rax)\nfldcw 2(%rsp)\nfnstsw (%rdx)\nfnclex\nstmxcsr -4(%rsp)\nldmxcsr (%r12)\n"
                                       "pcmpeqd %xmm1,%xmm2\npcmpeqd 16(%rax),%xmm15\nbswapl %eax\nbswapq %r9\nbswap %r11d\n"
                                       "fxsave (%rax)\nfxrstor 16(%rsp)\nfxsave64 (%rdi)\nfxrstor64 -512(%rbp)\nfxsave (%r12,%rcx,4)\nfxrstor64 (%r13)\n", directory, X86_ARCH_V3);
                // And naked functions' (#147): SSE2's movq, the x87's loads and stores, the string instructions, the flags,
                // and AVX-512's 64-bit element moves.
                asm_test_oracle(&test, ".text\nnaked: movq 56(%r12),%xmm0\nmovq %xmm1,160(%r12)\nmovq %rax,%xmm2\nmovq %xmm3,%rcx\nmovq %xmm4,%xmm5\n"
                                       "movq %xmm9,%xmm12\nmovq (%rsp),%xmm15\nmovq %rsp,%rbp\nmovq $5,8(%rax)\nfstpt 176(%r12)\nfldt (%rax)\nfstpl 8(%rsp)\n"
                                       "fldl -8(%rbp)\nflds 4(%rsp)\nfstps (%r9)\nrep movsb\nrep movsl\nrep movsq\nrep stosb\nrep stosw\nrep stosq\nrep lodsb\n"
                                       "movsb\nmovsw\nmovsl\nmovsq\nstosl\nlodsq\ncmpsb\nscasq\nrepe cmpsb\nrepe cmpsq\nrepne cmpsl\nrepe scasb\nrepne scasw\n"
                                       "repz scasl\nrepnz cmpsw\nrep cmpsb\npushfq\npopfq\n"
                                       ".intel_syntax noprefix\nvmovdqu64 zmm0,zmmword ptr [rdi+192]\nvmovdqu64 zmmword ptr [rdi+1152],zmm15\n"
                                       "vmovdqa64 zmm1,zmmword ptr [rax]\nvmovdqa64 zmmword ptr [rsp],zmm2\nvmovdqu64 zmm3,zmm4\npush qword ptr [rdi+128]\n"
                                       "pop qword ptr [rdi+128]\nrep movsb\nrep stosd\n", directory, X86_ARCH_V4);
                asm_test_oracle(&test, asm_test_segmented_movq, directory, 0);
                asm_test_oracle(&test, asm_test_mmx, directory, 0);
                asm_test_oracle(&test, asm_test_address32, directory, X86_ARCH_V4);
                asm_test_oracle(&test, asm_test_kmov, directory, X86_ARCH_V4);
                // And musl's (#147): the lock prefix on the instruction's line and as a statement of its own, past a
                // semicolon and a line (but before a 16-bit instruction, whose 66 GNU as then writes after the lock it
                // emits alone: our joined form's bytes are the line's, 66 f0), on every locked form's operations;
                // the exchanges, bit scans and hlt; SSE's scalar, conversion, logic and shift instructions; FMA3's
                // scalar forms; and the x87's operations on the stack's top, fnstsw into %ax and its integer loads and
                // stores by each suffix.
                asm_test_oracle(&test, ".text\nmusl: lock ; cmpxchg %ecx,(%rdx)\nlock ; cmpxchg %rcx,8(%rdx)\nlock cmpxchgb %cl,(%rdx)\nlock cmpxchgw %cx,(%rdx)\n"
                                       "lock ; xadd %eax,(%rdx)\nlock ; xaddq %rax,(%r12)\nlock ; xaddb %al,(%rdx)\nlock ; and %eax,(%rdx)\nlock ; or %rax,(%rdx)\n"
                                       "lock ; addl $1,(%rdx)\nlock ; subq $-128,(%rdx)\nlock adcw $300,(%rdx)\nlock ; sbbb $1,(%rdx)\nlock ; xorl %esi,(%rdi)\n"
                                       "lock\nincl (%rdx)\nlock ; decq (%rdx)\nlock notw (%rdx)\nlock ; negb (%rdx)\nlock ; andq $0xfffffffffffffff0,(%r9)\n"
                                       "movl %eax,(%rdx) ; lock ; orl $0,(%rsp)\ncmpxchg %ecx,%edx\nxadd %rax,(%rdi)\nxchg %eax,(%rdx)\n"
                                       "lock xchg %eax,(%rdx)\nlock ; xchgq %rcx,8(%rdx)\nlock xchgw %cx,(%rdx)\nlock\nxchgb %al,(%r9)\n"
                                       "bsf %rax,%rcx\nbsr %rax,%rcx ; xor $63,%rcx\nbsfl (%rdi),%eax\nbsrw %dx,%si\nhlt\nmov %fs:0,%rax\n"
                                       "sqrtsd %xmm1,%xmm0\nsqrtss (%rax),%xmm9\ncvtsd2si %xmm0,%rax\ncvtsd2si %xmm2,%eax\ncvtss2si %xmm0,%rcx\ncvtss2si 4(%rsp),%r8d\n"
                                       "cvttsd2si %xmm3,%rdx\ncvttss2si %xmm4,%esi\nandps %xmm1,%xmm0\nandpd 16(%rax),%xmm2\nandnps %xmm3,%xmm4\nandnpd %xmm5,%xmm6\n"
                                       "orps %xmm7,%xmm8\norpd %xmm9,%xmm10\npcmpeqd %xmm0,%xmm0\npsrlq $1,%xmm0\npsrld $1,%xmm11\npsllq $63,%xmm1\npslld $31,%xmm2\n"
                                       "psrlq %xmm1,%xmm2\npsrld (%rax),%xmm3\n"
                                       "vfmadd132sd %xmm1,%xmm2,%xmm0\nvfmadd132ss %xmm1,%xmm2,%xmm0\nvfmadd213sd (%rax),%xmm9,%xmm10\nvfmadd231ss %xmm11,%xmm12,%xmm13\n"
                                       "vfmsub132sd %xmm1,%xmm2,%xmm3\nvfmsub231ss %xmm1,%xmm2,%xmm3\nvfnmadd132sd %xmm4,%xmm5,%xmm6\nvfnmadd213ss 4(%rsp),%xmm5,%xmm6\n"
                                       "vfnmsub213ss %xmm7,%xmm8,%xmm9\nvfnmsub231sd %xmm7,%xmm8,%xmm15\n"
                                       "fsqrt\nfabs\nfchs\nfrndint\nfprem\nfprem1\nfscale\nfxtract\nf2xm1\nfyl2x\nfyl2xp1\nfpatan\nfptan\nfsin\nfcos\nfsincos\n"
                                       "fld1\nfldz\nfldpi\nfldl2e\nfldl2t\nfldlg2\nfldln2\nfxam\nftst\nfnstsw %ax\n"
                                       "fistpll (%rax)\nfistpq 8(%rsp)\nfistpl (%rdx)\nfistps (%rdx)\nfildll (%rax)\nfildq (%rax)\nfildl (%rax)\nfilds (%rax)\n"
                                       "fistl (%rcx)\nfists (%rcx)\nfisttpll (%rax)\nfisttpq (%rax)\nfisttpl (%rax)\nfisttps (%rax)\n"
                                       "rep; bsrq %rcx,%rax\nrep; bsrl %ecx,%eax\nrep bsfq (%rdi),%rdx\nrep\nbsf %r8,%r9\nrepz bsr %rax,%rbx\nrepe bsfl %esi,%edi\n"
                                       "rep bsrw %cx,%ax\nlzcnt %rax,%rcx\ntzcntl %eax,%ecx\n"
                                       ".intel_syntax noprefix\nlock cmpxchg dword ptr [rdx],ecx\nlock\nxadd qword ptr [rdx],rax\nlock add dword ptr [rsp],0\n"
                                       "lock inc word ptr [rdx]\nlock xchg dword ptr [rdx],ecx\nbsf rcx,rax\nbsr ecx,dword ptr [rdi]\nhlt\nsqrtsd xmm0,xmm1\ncvtsd2si rax,xmm0\nandps xmm0,xmm1\n"
                                       "psrlq xmm0,1\nvfmadd132sd xmm0,xmm2,xmm1\nfnstsw ax\nfistp qword ptr [rax]\nfild word ptr [rax]\nfisttp dword ptr [rax]\nfsqrt\n"
                                       "rep; bsr rax,rcx\nrep bsf ecx,dword ptr [rdi]\nlzcnt rcx,rax\n",
                                directory, X86_ARCH_V3);
                // The x87's stack registers (#147): st and st(i) in both syntaxes, every form of st(i) and GNU as's
                // operands left out (fxch, fcom and fucom alone; fadd st(i); faddp alone and of st(i); fcomi st(i); AT&T's bare
                // arithmetic mnemonics, its popping forms'),
                // and AT&T's subtraction and division with st(i) the destination, which GNU as assembles as Intel's
                // reversed forms, popping or not, st(0) among them.
                asm_test_oracle(&test, ".text\nx87: fxch\nfxch %st(2)\nfadd %st(1),%st\nfadd %st,%st(1)\nfadd %st(3)\nfaddp\nfaddp %st,%st(2)\nfaddp %st(2)\n"
                                       "fsub %st(1),%st\nfsub %st,%st(1)\nfsubr %st(1),%st\nfsubr %st,%st(1)\nfsubp %st,%st(1)\nfsubrp %st,%st(1)\nfsubp\n"
                                       "fsubrp\nfdiv %st(2),%st\nfdiv %st,%st(1)\nfdivr %st,%st(3)\nfdivp %st,%st(1)\nfdivrp %st,%st(1)\nfdivp\nfdivrp %st(4)\n"
                                       "fmul %st(1),%st\nfmul %st,%st(7)\nfmulp\nfmulp %st,%st(5)\nfld %st(1)\nfld %st\nfld %st(0)\nfst %st(2)\nfstp %st(1)\n"
                                       "fstp %st(0)\nfcom %st(1)\nfcom\nfcomp\nfcomp %st(3)\nfucom %st(2)\nfucom\nfucomp\nfucompp\nfcompp\nfcomi %st(1),%st\n"
                                       "fcomip %st(1),%st\nfucomi %st(1),%st\nfucomip %st(1),%st\nfcomi %st(2)\nfucomip %st(6)\nffree %st(3)\n"
                                       "fcmovb %st(1),%st\nfcmove %st(2),%st\nfcmovbe %st(3),%st\nfcmovu %st(4),%st\nfcmovnb %st(5),%st\nfcmovne %st(6),%st\n"
                                       "fcmovnbe %st(7),%st\nfcmovnu %st(1),%st\nfsub %st,%st\nfsubp %st,%st\nfdivr %st(0),%st(0)\nfadd %st,%st\n"
                                       "fadd\nfmul\nfsub\nfsubr\nfdiv\nfdivr\n"
                                       ".intel_syntax noprefix\nfxch\nfxch st(3)\nfadd st,st(1)\nfadd st(1),st\nfadd st(2)\nfsub st(1),st\nfsub st,st(1)\n"
                                       "fsubp st(1),st\nfsubrp st(2),st\nfsubp\nfdivp st(1),st\nfdiv st(3),st\nfdivr st(1),st\nfld st(1)\nfstp st(1)\nfst st(0)\n"
                                       "fcomi st,st(1)\nfucomip st,st(2)\nfcmovb st,st(1)\nfcom st(2)\nfcom\nffree st(7)\nfsub st,st\nfsubp st,st\n"
                                       "fld tbyte ptr [rax]\nfstp tbyte ptr [rsp+16]\nfld qword ptr [rax]\nfstp dword ptr [rdi]\n",
                                directory, 0);
                for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(reviewed); i += 1)
                {
                    asm_test_oracle(&test, reviewed[i], directory, 0);
                }
                if (padding.length != 0 && asm_test_gas_pads_like_2_47(&test, directory))
                {
                    asm_test_oracle(&test, padding.pointer, directory, 0);
                }
                else if (padding.length != 0)
                {
                    printf("assembler: this GNU as orders code padding unlike binutils 2.47, so only the known padding bytes were checked\n");
                }
                asm_test_execution(&test, directory);
                asm_test_driver(&test, directory);
                asm_test_target_driver(&test, directory);
                asm_test_preprocessing(&test, directory);
                asm_test_preprocessed_spacing(&test, directory);
                asm_test_compiler_corpus(&test, directory, keep);
                asm_test_program_corpus(&test, directory, keep);
            }
            const char* files[] = {"oracle.s", "oracle.o", "output", "errors", "function.o", "caller.c", "program", "direct", "driver.s", "driver.S", "driver.o", "driver-c.o", "values.h", "preprocessed.s"};
            for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(files); i += 1)
            {
                char path[PATH_MAX];
                snprintf(path, sizeof(path), "%s/%s", directory, files[i]);
                unlink(path);
            }
            rmdir(directory);
        }
        else
        {
            asm_test_check(&test, false, "temporary directory", 0);
        }
    }
    printf("assembler: %llu checks, %llu failures (seed %llu, fuzz %u)\n", (unsigned long long)test.checks, (unsigned long long)test.failures, (unsigned long long)seed, fuzz);
    arena_release(&test.scalar);
    arena_release(&test.vector);
    arena_release(&arena);
    oracle_cache_report(oracle_cache(), "test-assembler");
    oracle_epoch_end(epoch);
    return valid && test.failures == 0 ? 0 : 1;
}
