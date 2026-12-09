// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Real resource files, independently stated object bytes and Clang's object oracle exercise the compact handoff.
// Resource length must not change parser-token, graph-node or initializer-part counts for a flat byte array.

static void check_embed_test_driver(CheckTest* test, const char* directory, const char* resource)
{
    char source_path[192];
    char executable[192];
    char out[192];
    char err[192];
    snprintf(source_path, sizeof(source_path), "%s/driver.c", directory);
    snprintf(executable, sizeof(executable), "%s/driver", directory);
    snprintf(out, sizeof(out), "%s/out", directory);
    snprintf(err, sizeof(err), "%s/err", directory);
    char source[2048];
    snprintf(source, sizeof(source),
        "static const unsigned char global_blob[]={\n#embed \"%s\" limit(513) prefix(5,) suffix(,6)\n};\n"
        "int get(int i){return global_blob[i];}\n"
        "int check(void){unsigned char local_blob[520]={\n#embed \"%s\" limit(513) prefix(5,) suffix(,6)\n};"
        "for(int i=0;i<513;i++){unsigned char value=i*37+i/251;"
        "if(local_blob[i+1]!=value||get(i+1)!=value)return 1;}"
        "return sizeof global_blob!=515||sizeof local_blob!=520||get(0)!=5||get(514)!=6||"
        "local_blob[0]!=5||local_blob[514]!=6||local_blob[519]!=0;}\n"
        "int main(void){return check();}\n", resource, resource);
    const bool written = parse_test_write(source_path, source, strlen(source));
    check_test_expect(test, written, "production-driver embed source fixture");
    for (uint32_t path = 0; written && path < 4; path += 1)
    {
        char* lanes = path < 2 ? "--lanes=1" : "--lanes=3";
        char* vector[] = { "/proc/self/exe", "-std=c23", lanes, "-o", executable, source_path, NULL };
        char* scalar[] = { "/proc/self/exe", "--scalar", "-std=c23", lanes, "-o", executable, source_path, NULL };
        char* run[] = { executable, NULL };
        const bool compiled = object_test_run(path % 2 == 0 ? vector : scalar, out, err) == 0;
        check_test_expect(test, compiled && object_test_run(run, out, err) == 0,
                          "production C23 driver compiles and runs static and automatic embed bytes with independent assertions");
    }
    char* deferred[] = { "/proc/self/exe", "test-checker-corpus", "--deferred", "3", "--symbols", "--symbols-minimum", "1", "-std=c23", source_path, NULL };
    const bool deferred_checked = written && object_test_run(deferred, out, err) == 0;
    Arena scratch = arena_reserve(UINT64_C(1) << 16);
    const String8 deferred_output = deferred_checked ? object_test_read_file(&scratch, out) : (String8){ 0 };
    const char summary[] = "units=1 source_order=0 bodies=3 differences=0";
    bool merged = false;
    for (uint64_t i = 0; deferred_output.pointer != NULL && i + sizeof(summary) - 1 <= deferred_output.length; i += 1)
    {
        merged |= memcmp(deferred_output.pointer + i, summary, sizeof(summary) - 1) == 0;
    }
    check_test_expect(test, deferred_checked && merged, "three deferred body lanes merge resource initializer modes and borrowed PP spans with source-order and Clang agreement");
    snprintf(source, sizeof(source), "unsigned char excess[3]={\n#embed \"%s\" limit(7) suffix(,99,98)\n};\n", resource);
    const bool excess_written = parse_test_write(source_path, source, strlen(source));
    char* syntax[] = { "/proc/self/exe", "-std=c23", "-fsyntax-only", source_path, NULL };
    const bool checked = excess_written && object_test_run(syntax, out, err) == 0;
    arena_pop_to(&scratch, 0);
    const String8 diagnostic = checked ? object_test_read_file(&scratch, err) : (String8){ 0 };
    uint32_t warnings = 0;
    for (uint64_t i = 0; diagnostic.pointer != NULL && i + 8 <= diagnostic.length; i += 1)
    {
        warnings += memcmp(diagnostic.pointer + i, "warning:", 8) == 0;
    }
    check_test_expect(test, checked && warnings == 1, "production driver emits exactly one excess warning before the ignored resource and suffix tail");
    arena_release(&scratch);
    unlink(source_path);
    unlink(executable);
    unlink(out);
    unlink(err);
}

static void check_embed_test_compact(CheckTest* test, const char* resource, const uint8_t* expected, uint32_t length, bool truncated)
{
    char source[256];
    if (truncated)
    {
        snprintf(source, sizeof(source), "const unsigned char compact[%u]={\n#embed \"%s\" suffix(,99,98)\n};\n", length, resource);
    }
    else
    {
        snprintf(source, sizeof(source), "const unsigned char compact[]={\n#embed \"%s\"\n};\n", resource);
    }
    for (uint32_t path = 0; path < 2; path += 1)
    {
        static InternTable identifiers;
        static Preprocessor pp;
        static Parser parser;
        CheckTestTypes types = { 0 };
        Arena input_arena = arena_reserve(UINT64_C(1) << 26);
        Arena output = arena_reserve(UINT64_C(1) << 26);
        Arena bytes = arena_reserve(UINT64_C(1) << 26);
        Arena scratch = arena_reserve(UINT64_C(1) << 26);
        const PPOptions pp_options = {
            .language = { .standard = 2023 },
            .no_standard_includes = true,
            .scalar = path == 0,
        };
        const ParseOptions parse_options = { .scalar = path == 0 };
        const CheckOptions options = { 0 };
        bool ready = intern_initialize(&identifiers) && pp_initialize(&pp, &pp_options, &identifiers) &&
                     pp_run_source(&pp, "compact-embed.c", (const uint8_t*)source, (uint32_t)strlen(source)) && check_test_types_open(&types) &&
                     parse_initialize(&parser, &parse_options, pp_options.language) && parse_translation_unit(&parser, &pp);
        CheckInput input = { 0 };
        CheckStream stream = { 0 };
        CheckInitializers initializers = { 0 };
        CheckDataInput data = { 0 };
        ready = ready && check_input(&input, &parser, &pp, &types.table, &input_arena, &scratch) && input.report_count == 0 &&
                check_graph_run(&types.table, &input.graph, &input_arena, &scratch, &options, &stream) && stream.report_count == 0 &&
                check_initializers_run(&initializers, &input, &stream, &parser, &types.table, &input_arena, &scratch);
        check_test_expect(test, ready, "large embed resource reaches checked initializer plans on both paths");
        if (ready)
        {
            const CheckInitializer* plan = initializers.count == 1 ? initializers.plans : NULL;
            const CheckInitPart* part = plan != NULL && plan->count == 1 ? plan->parts : NULL;
            check_test_expect(test, pp.embed_count == 1 && pp.output.count < 32 && parser.tokens.count < 32 && input.graph.count < 16 &&
                                   part != NULL && plan->object_size == length && part->kind == CHECK_INIT_BYTES && part->byte_count == length &&
                                   plan->warning_count == (uint32_t)truncated && initializers.warning_count == (uint32_t)truncated &&
                                   memcmp(part->bytes, expected, length) == 0,
                              "resource size leaves token, graph and part counts bounded and preserves every byte without a terminator");
            const bool emitted = check_data_input(&data, &input, &stream, &parser, &identifiers, &types.table, &output, &bytes, &scratch);
            const SymbolId symbol = emitted ? check_init_test_symbol(&data.link, "compact") : 0;
            const AtomId atom = symbol != 0 ? data.link.symbols.atom[symbol] : 0;
            check_test_expect(test, atom != 0 && data.link.atoms.size[atom] == length && data.link.atoms.bytes[atom] != NULL &&
                                   memcmp(data.link.atoms.bytes[atom], expected, length) == 0,
                              "large embed static object matches independently generated resource bytes");
        }
        check_test_expect(test, scratch.length == 0, "embed plans and static emission restore scratch");
        parse_release(&parser);
        pp_release(&pp);
        intern_release(&identifiers);
        check_test_types_close(&types);
        arena_release(&scratch);
        arena_release(&bytes);
        arena_release(&output);
        arena_release(&input_arena);
    }
}

// Enough ordinary values to admit the literal-table shortcut must not make a resource look like one scalar token.
static void check_embed_test_mixed(CheckTest* test, const char* resource, const uint8_t* expected)
{
    char source[2048];
    size_t length = (size_t)snprintf(source, sizeof(source), "unsigned char mixed[]={");
    for (uint32_t i = 0; i < 127; i += 1)
    {
        length += (size_t)snprintf(source + length, sizeof(source) - length, "0,");
    }
    snprintf(source + length, sizeof(source) - length, "\n#embed \"%s\"\n};\n", resource);
    for (uint32_t path = 0; path < 2; path += 1)
    {
        static InternTable identifiers;
        static Preprocessor pp;
        static Parser parser;
        CheckTestTypes types = { 0 };
        Arena output = arena_reserve(UINT64_C(1) << 26);
        Arena scratch = arena_reserve(UINT64_C(1) << 26);
        const PPOptions pp_options = { .language = { .standard = 2023 }, .no_standard_includes = true, .scalar = path == 0 };
        const ParseOptions parse_options = { .scalar = path == 0 };
        const CheckOptions options = { 0 };
        CheckInput input = { 0 };
        CheckStream stream = { 0 };
        CheckInitializers plans = { 0 };
        bool ready = intern_initialize(&identifiers) && pp_initialize(&pp, &pp_options, &identifiers) &&
                     pp_run_source(&pp, "mixed-embed.c", (const uint8_t*)source, (uint32_t)strlen(source)) &&
                     check_test_types_open(&types) && parse_initialize(&parser, &parse_options, pp_options.language) &&
                     parse_translation_unit(&parser, &pp) && check_input(&input, &parser, &pp, &types.table, &output, &scratch) &&
                     input.report_count == 0 && check_graph_run(&types.table, &input.graph, &output, &scratch, &options, &stream) &&
                     stream.report_count == 0 && check_initializers_run(&plans, &input, &stream, &parser, &types.table, &output, &scratch);
        uint8_t bytes[134] = { 0 };
        ready = ready && plans.count == 1 && plans.plans[0].object_size == sizeof(bytes) &&
                check_init_object_bytes(&types.table, plans.plans, bytes, sizeof(bytes)) && memcmp(bytes + 127, expected, 7) == 0;
        for (uint32_t i = 0; ready && i < 127; i += 1)
        {
            ready = bytes[i] == 0;
        }
        check_test_expect(test, ready && !input.resource, "literal-table fallback retains 127 ordinary values and all seven resource bytes");
        parse_release(&parser);
        pp_release(&pp);
        intern_release(&identifiers);
        check_test_types_close(&types);
        arena_release(&scratch);
        arena_release(&output);
    }
}

static void check_embed_test_recovery(CheckTest* test, const char* resource)
{
    static const char* const endings[] = { "int bad = ;\n", "int bad(void){return 1;\n" };
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(endings); i += 1)
    {
        char source[512];
        snprintf(source, sizeof(source), "unsigned char good[]={\n#embed \"%s\"\n};\n%s", resource, endings[i]);
        static InternTable identifiers;
        static Preprocessor pp;
        static Parser parser;
        Arena output = arena_reserve(UINT64_C(1) << 24);
        Arena scratch = arena_reserve(UINT64_C(1) << 24);
        const PPOptions pp_options = { .language = { .standard = 2023 }, .no_standard_includes = true };
        const ParseOptions parse_options = { 0 };
        bool ready = intern_initialize(&identifiers) && pp_initialize(&pp, &pp_options, &identifiers) &&
                     pp_run_source(&pp, "recovery-embed.c", (const uint8_t*)source, (uint32_t)strlen(source)) &&
                     parse_initialize(&parser, &parse_options, pp_options.language);
        if (ready)
        {
            (void)parse_translation_unit(&parser, &pp);
        }
        CheckPrefix prefix = { 0 };
        CheckRepair repair = { 0 };
        ready = ready && parser.errors != 0 &&
                (i == 0 ? check_prefix_make(&prefix, &parser, &output, &scratch) == CHECK_PREFIX_READY :
                          check_repair_make(&repair, &parser, &pp, &output, &scratch) == CHECK_REPAIR_READY);
        const Parser* view = i == 0 ? &prefix.parser : &repair.parser;
        uint32_t found = 0;
        for (uint32_t token = 0; ready && token < view->tokens.count; token += 1)
        {
            uint32_t length = 0;
            const uint8_t* bytes = parse_embed_bytes(view, token, &length);
            found += bytes != NULL && length == 7;
        }
        check_test_expect(test, ready && found == 1, "diagnostic prefix and repair views retain the original borrowed resource operand");
        parse_release(&parser);
        pp_release(&pp);
        intern_release(&identifiers);
        arena_release(&scratch);
        arena_release(&output);
    }
}

// Elements other than bytes (#4374): each resource byte is an int constant converted to its element or member, in static
// objects (their bytes against stated values and Clang's object) and automatic ones (run against Clang's program). A
// bit-field's truncation, which Clang warns per element, and a pointer element, which Clang rejects, are refused.
// The driver's whole pipeline (`-c` and link; the tape leaves these units to it) under C17 and C23: the program checks its
// own values, and its warnings, #embed's -Wc23-extensions before C23 alone, are Clang's lines.
static void check_embed_test_elements_driver(CheckTest* test, const char* resource, const char* clang)
{
    char directory[] = "/tmp/buster-check-embed-elements-XXXXXX";
    const bool created = mkdtemp(directory) != NULL;
    char source_path[192];
    char executable[192];
    char out[192];
    char err[192];
    char clang_err[192];
    snprintf(source_path, sizeof(source_path), "%s/elements.c", directory);
    snprintf(executable, sizeof(executable), "%s/elements", directory);
    snprintf(out, sizeof(out), "%s/out", directory);
    snprintf(err, sizeof(err), "%s/err", directory);
    snprintf(clang_err, sizeof(clang_err), "%s/clang-err", directory);
    char source[2048];
    snprintf(source, sizeof(source),
        "static const int a[]={\n#embed \"%s\"\n};\n"
        "struct S{int a,b;} s={\n#embed \"%s\" limit(2)\n};\n"
        "long l[]={\n#embed \"%s\" prefix(-1,) suffix(,300)\n};\n"
        "static int f(void){int e[]={\n#embed \"%s\"\n};return e[1]+e[6]+(int)sizeof e;}\n"
        "int main(void){return a[3]!=128||a[5]!=255||sizeof a!=28||s.a!=0||s.b!=1||l[0]!=-1||l[6]!=255||l[8]!=300||f()!=71;}\n",
        resource, resource, resource, resource);
    const bool written = created && parse_test_write(source_path, source, strlen(source));
    check_test_expect(test, written, "embed elements driver source fixture");
    Arena scratch = arena_reserve(UINT64_C(1) << 16);
    const char* const standards[] = { "-std=c17", "-std=c23" };
    for (uint32_t i = 0; written && i < BUSTER_ARRAY_LENGTH(standards); i += 1)
    {
        char* compile[] = { "/proc/self/exe", (char*)standards[i], "-o", executable, source_path, NULL };
        char* run[] = { executable, NULL };
        const bool compiled = object_test_run(compile, out, err) == 0;
        arena_pop_to(&scratch, 0);
        const String8 diagnostics = compiled ? object_test_read_file(&scratch, err) : (String8){ 0 };
        check_test_expect(test, compiled && object_test_run(run, out, clang_err) == 0,
                          "the driver compiles and runs #embed into int and long arrays and a struct's members (#4374)");
        if (clang != NULL && compiled)
        {
            char* oracle[] = { (char*)clang, (char*)standards[i], "-fsyntax-only", source_path, NULL };
            const bool ran = object_test_run(oracle, out, clang_err) == 0;
            const String8 expected = ran ? object_test_read_file(&scratch, clang_err) : (String8){ 0 };
            uint32_t ours = 0;
            uint32_t theirs = 0;
            for (uint64_t at = 0; diagnostics.pointer != NULL && at + 8 <= diagnostics.length; at += 1)
            {
                ours += memcmp(diagnostics.pointer + at, "warning:", 8) == 0;
            }
            for (uint64_t at = 0; expected.pointer != NULL && at + 8 <= expected.length; at += 1)
            {
                theirs += memcmp(expected.pointer + at, "warning:", 8) == 0;
            }
            check_test_expect(test, ran && ours == theirs && ours == (i == 0 ? 4u : 0u),
                              "the driver's #embed element warnings are Clang's: -Wc23-extensions before C23 alone");
        }
    }
    arena_release(&scratch);
    unlink(source_path);
    unlink(executable);
    unlink(out);
    unlink(err);
    unlink(clang_err);
    if (created)
    {
        rmdir(directory);
    }
}

static void check_embed_test_elements(CheckTest* test, const char* resource, const char* empty, const char* clang, CLanguage language)
{
    check_embed_test_elements_driver(test, resource, clang);
    char source[4096];
    snprintf(source, sizeof(source),
        "int wider[]={\n#embed \"%s\"\n};\n"
        "const long longs[]={\n#embed \"%s\" limit(3) prefix(-1,) suffix(,300)\n};\n"
        "short none[]={\n#embed \"%s\" prefix(7,) if_empty(9)\n};\n"
        "unsigned offset_words[]={\n#embed \"%s\" clang::offset(4)\n};\n"
        "struct Pair{int a;int b;} pair={\n#embed \"%s\" limit(2)\n};\n"
        "struct Mixed{unsigned char c[2];short s;float f;double d;} mixed={\n#embed \"%s\" limit(5)\n};\n"
        "int designated_words[4]={[1]=\n#embed \"%s\" limit(2)\n};\n"
        "long rows[][2]={\n#embed \"%s\" limit(3)\n};\n"
        "volatile unsigned char volatile_bytes[]={\n#embed \"%s\" limit(2)\n};\n"
        "signed char signed_words[2][2]={\n#embed \"%s\" clang::offset(3) limit(3)\n};\n",
        resource, resource, empty, resource, resource, resource, resource, resource, resource, resource);
    static const CheckInitExpected expected[] = {
        {
            .name = "wider",
            .bytes = { 0, 0, 0, 0, 1, 0, 0, 0, 127, 0, 0, 0, 128, 0, 0, 0, 254, 0, 0, 0, 255, 0, 0, 0, 42, 0, 0, 0 },
            .size = 28,
            .class = BUSTER_LINK_CLASS_DATA,
        },
        {
            .name = "longs",
            .bytes = { 255, 255, 255, 255, 255, 255, 255, 255, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 127, 0, 0, 0, 0, 0, 0, 0,
                       44, 1, 0, 0, 0, 0, 0, 0 },
            .size = 40,
            .class = BUSTER_LINK_CLASS_RODATA,
        },
        {
            .name = "none",
            .bytes = { 9, 0 },
            .size = 2,
            .class = BUSTER_LINK_CLASS_DATA,
        },
        {
            .name = "offset_words",
            .bytes = { 254, 0, 0, 0, 255, 0, 0, 0, 42, 0, 0, 0 },
            .size = 12,
            .class = BUSTER_LINK_CLASS_DATA,
        },
        {
            .name = "pair",
            .bytes = { 0, 0, 0, 0, 1, 0, 0, 0 },
            .size = 8,
            .class = BUSTER_LINK_CLASS_DATA,
        },
        {
            // c {0, 1}, s 127, f 128.0f, d 254.0.
            .name = "mixed",
            .bytes = { 0, 1, 127, 0, 0, 0, 0, 0x43, 0, 0, 0, 0, 0, 0xC0, 0x6F, 0x40 },
            .size = 16,
            .class = BUSTER_LINK_CLASS_DATA,
        },
        {
            .name = "designated_words",
            .bytes = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0 },
            .size = 16,
            .class = BUSTER_LINK_CLASS_DATA,
        },
        {
            .name = "rows",
            .bytes = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 127, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
            .size = 32,
            .class = BUSTER_LINK_CLASS_DATA,
        },
        {
            .name = "volatile_bytes",
            .bytes = { 0, 1 },
            .size = 2,
            .class = BUSTER_LINK_CLASS_DATA,
        },
        {
            .name = "signed_words",
            .bytes = { 128, 254, 255, 0 },
            .size = 4,
            .class = BUSTER_LINK_CLASS_DATA,
        },
    };
    check_init_test_source_language(test, source, expected, BUSTER_ARRAY_LENGTH(expected), true, true, clang, language);
    // Each element converts to _Bool, 0 or 1. Clang 23 copies a static _Bool array's resource bytes raw (127 here),
    // which no _Bool holds, so its object is no oracle for this one.
    static const CheckInitExpected flags[] = {
        {
            .name = "flags",
            .bytes = { 0, 1, 1 },
            .size = 3,
            .class = BUSTER_LINK_CLASS_DATA,
        },
    };
    snprintf(source, sizeof(source), "_Bool flags[]={\n#embed \"%s\" limit(3)\n};\n", resource);
    check_init_test_source_language(test, source, flags, BUSTER_ARRAY_LENGTH(flags), true, true, NULL, language);
    snprintf(source, sizeof(source), "struct Bits{int a:3;int b:5;} bits={\n#embed \"%s\" limit(2)\n};\n", resource);
    check_init_test_source_language(test, source, NULL, 0, false, false, NULL, language);
    snprintf(source, sizeof(source), "int* pointers[]={\n#embed \"%s\" limit(2)\n};\n", resource);
    check_init_test_source_language(test, source, NULL, 0, false, false, NULL, language);
    snprintf(source, sizeof(source),
        "int tested(int x){int a[9]={\n#embed \"%s\" prefix(9,) suffix(,8)\n};"
        "long b[]={\n#embed \"%s\"\n};"
        "unsigned short c[64]={\n#embed \"%s\" prefix(1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,)\n};"
        "struct{short s;float f;unsigned char c[2];double d;_Bool e;} m={\n#embed \"%s\" limit(5) suffix(,3)\n};"
        "volatile int v[]={\n#embed \"%s\" limit(2)\n};"
        "unsigned u=(unsigned)x;"
        "return a[u%%9]+(int)b[u%%7]+c[u%%64]+c[(u+30)%%64]+m.s+(int)m.f+m.c[1]+(int)m.d+m.e+v[u%%2]+(int)(sizeof a+sizeof b);}\n",
        resource, resource, resource, resource, resource);
    check_test_program_source(test, source, "automatic embed elements wider than bytes, struct members and a volatile array", clang);
}

static void check_test_embed_initializers(CheckTest* test, const char* clang)
{
    char directory[] = "/tmp/buster-check-embed-XXXXXX";
    const bool created = mkdtemp(directory) != NULL;
    char resource[160];
    char empty[160];
    snprintf(resource, sizeof(resource), "%s/data.bin", directory);
    snprintf(empty, sizeof(empty), "%s/empty.bin", directory);
    const uint8_t bytes[] = { 0, 1, 127, 128, 254, 255, 42 };
    const bool written = created && parse_test_write(resource, (const char*)bytes, sizeof(bytes)) && parse_test_write(empty, "", 0);
    check_test_expect(test, written, "embed fixture resource files");
    if (written)
    {
        check_embed_test_mixed(test, resource, bytes);
        check_embed_test_recovery(test, resource);
        char source[4096];
        snprintf(source, sizeof(source),
            "unsigned char embedded[]={\n#embed \"%s\"\n};\n"
            "signed char signed_bytes[]={\n#embed \"%s\"\n};\n"
            "unsigned char surrounded[10]={\n#embed \"%s\" prefix(9,) suffix(,8)\n};\n"
            "unsigned char limited[]={\n#embed \"%s\" limit(3)\n};\n"
            "unsigned char offset_bytes[]={\n#embed \"%s\" clang::offset(2) limit(3)\n};\n"
            "unsigned char empty_bytes[]={\n#embed \"%s\" prefix(9,) suffix(,8) if_empty(5,6)\n};\n"
            "unsigned char zero_limit[]={\n#embed \"%s\" limit(0) prefix(9,) suffix(,8) if_empty(4)\n};\n"
            "unsigned char designated[12]={[3]=\n#embed \"%s\"\n};\n"
            "unsigned char rows[][3]={\n#embed \"%s\" limit(6)\n};\n"
            "struct Packet{unsigned char a[3];unsigned char b[4];} packet={\n#embed \"%s\"\n};\n"
            "unsigned char excess[3]={\n#embed \"%s\"\n};\n"
            "int one[]={\n#embed \"%s\" limit(1) prefix(3,)\n};\n",
            resource, resource, resource, resource, resource, empty, resource, resource, resource, resource, resource, resource);
        static const CheckInitExpected expected[] = {
            {
                .name = "embedded",
                .bytes = { 0, 1, 127, 128, 254, 255, 42 },
                .size = 7,
                .class = BUSTER_LINK_CLASS_DATA,
            },
            {
                .name = "signed_bytes",
                .bytes = { 0, 1, 127, 128, 254, 255, 42 },
                .size = 7,
                .class = BUSTER_LINK_CLASS_DATA,
            },
            {
                .name = "surrounded",
                .bytes = { 9, 0, 1, 127, 128, 254, 255, 42, 8, 0 },
                .size = 10,
                .class = BUSTER_LINK_CLASS_DATA,
            },
            {
                .name = "limited",
                .bytes = { 0, 1, 127 },
                .size = 3,
                .class = BUSTER_LINK_CLASS_DATA,
            },
            {
                .name = "offset_bytes",
                .bytes = { 127, 128, 254 },
                .size = 3,
                .class = BUSTER_LINK_CLASS_DATA,
            },
            {
                .name = "empty_bytes",
                .bytes = { 5, 6 },
                .size = 2,
                .class = BUSTER_LINK_CLASS_DATA,
            },
            {
                .name = "zero_limit",
                .bytes = { 4 },
                .size = 1,
                .class = BUSTER_LINK_CLASS_DATA,
            },
            {
                .name = "designated",
                .bytes = { 0, 0, 0, 0, 1, 127, 128, 254, 255, 42, 0, 0 },
                .size = 12,
                .class = BUSTER_LINK_CLASS_DATA,
            },
            {
                .name = "rows",
                .bytes = { 0, 1, 127, 128, 254, 255 },
                .size = 6,
                .class = BUSTER_LINK_CLASS_DATA,
            },
            {
                .name = "packet",
                .bytes = { 0, 1, 127, 128, 254, 255, 42 },
                .size = 7,
                .class = BUSTER_LINK_CLASS_DATA,
            },
            {
                .name = "excess",
                .bytes = { 0, 1, 127 },
                .size = 3,
                .class = BUSTER_LINK_CLASS_DATA,
            },
            {
                .name = "one",
                .bytes = { 3, 0, 0, 0, 0, 0, 0, 0 },
                .size = 8,
                .class = BUSTER_LINK_CLASS_DATA,
            },
        };
        const CLanguage language = { .standard = 2023, .gnu = true };
        check_init_test_source_language(test, source, expected, BUSTER_ARRAY_LENGTH(expected), true, true, clang, language);
        check_embed_test_compact(test, resource, bytes, 3, true);
        check_embed_test_elements(test, resource, empty, clang, language);
        snprintf(source, sizeof(source), "unsigned char ranged[10]={[0 ... 3]=\n#embed \"%s\"\n};\n", resource);
        check_init_test_source_language(test, source, NULL, 0, false, false, NULL, language);
        snprintf(source, sizeof(source), "unsigned char changed[]={\n#embed \"%s\" prefix(+)\n};\n", resource);
        check_init_test_source_language(test, source, NULL, 0, false, false, NULL, language);
        snprintf(source, sizeof(source), "int take(int,int);int f(void){return take(\n#embed \"%s\" limit(2)\n);}\n", resource);
        check_init_test_source_language(test, source, NULL, 0, false, false, NULL, language);
        snprintf(source, sizeof(source),
            "int tested(int x){unsigned char a[12]={\n#embed \"%s\" prefix(9,) suffix(,8)\n};"
            "signed char b[]={\n#embed \"%s\"\n};"
            "return a[(unsigned)x%%12]+b[(unsigned)x%%7]+sizeof a+sizeof b;}\n", resource, resource);
        check_test_program_source(test, source, "automatic compact embed, signed conversions and zero tail", clang);

        const uint32_t large_size = 8u << 20;
        uint8_t* large = malloc(large_size);
        char large_resource[160];
        snprintf(large_resource, sizeof(large_resource), "%s/large.bin", directory);
        if (large != NULL)
        {
            for (uint32_t i = 0; i < large_size; i += 1)
            {
                large[i] = (uint8_t)(i * 37 + i / 251);
            }
        }
        const bool large_written = large != NULL && parse_test_write(large_resource, (const char*)large, large_size);
        check_test_expect(test, large_written, "large embed resource fixture");
        if (large_written)
        {
            check_embed_test_compact(test, large_resource, large, large_size, false);
            check_embed_test_driver(test, directory, large_resource);
            snprintf(source, sizeof(source),
                "int tested(int x){unsigned char a[520]={\n#embed \"%s\" limit(513) prefix(5,) suffix(,6)\n};"
                "return a[(unsigned)x%%520]+a[0]+a[513]+a[514]+a[519]+sizeof a;}\n", large_resource);
            check_test_program_source_limits(test, source, "pooled automatic embed keeps code bounded", clang, false, 1, 256);
        }
        unlink(large_resource);
        free(large);
    }
    if (created)
    {
        unlink(resource);
        unlink(empty);
        rmdir(directory);
    }
}
