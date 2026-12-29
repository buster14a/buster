// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The driver's options against GNU ld and lld: what --require-defined, -u and the entry bring in from archives and leave
// in the symbol tables (#6638), what --exclude-libs keeps out of .dynsym (#6640), and each long option with one dash and
// with two (#6641). Every line is a row of a table with what each of the three linkers has to make of it. This one links
// it on one lane and on three, into the same bytes; with --cross-check GNU ld and lld link it as well, so that a row
// can't expect what they don't do. Include after tests/linker/driver.c, whose helpers it uses.

// The inputs, in a directory of their own for their names. An archive NAME.a holds NAME.o.
static const struct
{
    const char* name;
    const char* text;
} foreign_options_test_sources[] = {
    { "start", ".globl _start\n_start: mov $42,%edi\nmov $60,%eax\nsyscall\n" },
    { "extra", ".section .text.extra,\"ax\",@progbits\n.globl extra\n.type extra,@function\nextra: ret\n" },
    { "weak", ".weak extra\n.type extra,@function\nextra: ret\n" },
    // With a global one beside it, for the archive's index.
    { "local", ".local extra\n.type extra,@function\nextra: ret\n.globl beside\nbeside: ret\n" },
    { "hidden", ".globl extra\n.hidden extra\n.type extra,@function\nextra: ret\n" },
    { "common", ".comm extra,8,8\n" },
    { "absolute", ".globl extra\n.set extra,42\n" },
    { "reference", ".globl _start\n_start: call extra\nmov $60,%eax\nsyscall\n" },
    { "dropped", ".section .text.dropped,\"ax\",@progbits\n.globl dropped\ndropped: call extra@PLT\nret\n" },
    { "member", ".globl extra\nextra: ret\n.globl beside\nbeside: ret\n" },
    { "versioned", ".globl impl\n.type impl,@function\nimpl: ret\n.symver impl,extra@V1\n" },
    { "default", ".globl impl\n.type impl,@function\nimpl: ret\n.symver impl,extra@@V1\n" },
    { "caller", ".globl caller\ncaller: call _start\nret\n" },
    { "bound", ".section bound,\"aw\",@progbits\n.quad 1\n" },
    // Entries whose names are what is left of a long option's word, or nearly, without its first two bytes.
    { "entries", ".globl mit_relocs\nmit_relocs: mov $42,%edi\nmov $60,%eax\nsyscall\n"
                 ".globl \"mit-relocsx\"\n\"mit-relocsx\": mov $42,%edi\nmov $60,%eax\nsyscall\n" },
    { "libhide", ".globl hidden\n.type hidden,@function\nhidden: ret\n.data\n.globl hidden_data\n.type hidden_data,@object\nhidden_data: .long 6\n.size hidden_data,4\n" },
    { "libshow", ".globl shown\n.type shown,@function\nshown: ret\n" },
    { "use", ".globl use\n.type use,@function\nuse: jmp hidden@PLT\n" },
};

static const struct
{
    const char* name;
    const char* text;
} foreign_options_test_scripts[] = {
    { "assign.ld", "SECTIONS { . = 0x400000; .text : { *(.text*) } extra = .; }\n" },
    { "provide.ld", "SECTIONS { . = 0x400000; .text : { *(.text*) } PROVIDE(extra = .); }\n" },
    { "plain.ld", "SECTIONS { . = 0x400000; .text : { *(.text*) } bound : { *(bound) } }\n" },
    { "one.map", "V1 { global: *; };\n" },
    { "end.ld", "SECTIONS { . = 0x400000; .text : { *(.text*) _end = .; } PROVIDE(end = 7); }\n" },
    // For -r, which takes no address.
    { "relink.ld", "SECTIONS { .text : { *(.text*) } }\n" },
    { "relink-assign.ld", "SECTIONS { .text : { *(.text*) _end = .; } extra = 9; PROVIDE(end = 7); }\n" },
    { "relink-provide.ld", "SECTIONS { .text : { *(.text*) } PROVIDE(extra = .); }\n" },
    { "one.list", "{ foo; };\n" },
    { "renamed.ld", "SECTIONS { . = 0x400000; .text : { *(.text*) } other : { *(bound) } }\n" },
};

typedef enum ForeignOptionsTestLinker
{
    FOREIGN_OPTIONS_TEST_OURS,
    FOREIGN_OPTIONS_TEST_GNU,
    FOREIGN_OPTIONS_TEST_LLD,
    FOREIGN_OPTIONS_TEST_LINKERS,
} ForeignOptionsTestLinker;

static const char* const foreign_options_test_linkers[FOREIGN_OPTIONS_TEST_LINKERS] = { "link-foreign", "ld.bfd", "ld.lld" };

typedef struct ForeignOptionsTest ForeignOptionsTest;
struct ForeignOptionsTest
{
    ForeignTestTally tally;
    // The inputs' directory, and the loader's path for a PIE.
    const char* directory;
    String8 interpreter;
    Arena* arena;
    // The linkers that a row runs: this one alone, or all.
    uint32_t linkers;
};

// One word's text at `text`: '@' stands for the inputs' directory, '%' for the loader and '~' for an '@'. A word that starts with '?' is a
// name that has to be defined, --require-defined=NAME, or in lld, which has no such option, the reference it makes,
// --undefined=NAME.
static void foreign_options_test_word(const ForeignOptionsTest* test, ForeignOptionsTestLinker linker, const char* word, uint64_t length, char* text, uint64_t capacity)
{
    uint64_t used = 0;
    for (uint64_t i = 0; i < length && used < capacity; i += 1)
    {
        const char letter[2] = { word[i] == '~' ? '@' : word[i], 0 };
        const char* const required = linker == FOREIGN_OPTIONS_TEST_LLD ? "--undefined=" : "--require-defined=";
        const char* const piece = word[i] == '@' ? test->directory : word[i] == '%' ? test->interpreter.pointer : word[i] == '?' && i == 0 ? required : letter;
        used += (uint64_t)snprintf(text + used, capacity - used, "%s%s", piece, word[i] == '@' ? "/" : "");
    }
}

// Links `words`, separated by spaces, with `linker`: the output's bytes, or none for a refused line. *messages is what the
// linker wrote to its standard error.
static String8 foreign_options_test_link(ForeignOptionsTest* test, ForeignOptionsTestLinker linker, const char* lanes, const char* words, String8* messages)
{
    Arena* arena = test->arena;
    ForeignTestPath output;
    ForeignTestPath printed;
    ForeignTestPath errors;
    snprintf(output, sizeof(output), "%s/output", test->directory);
    snprintf(printed, sizeof(printed), "%s/output.out", test->directory);
    snprintf(errors, sizeof(errors), "%s/output.err", test->directory);
    unlink(output);
    char* arguments[40];
    uint32_t count = 0;
    if (linker == FOREIGN_OPTIONS_TEST_OURS)
    {
        arguments[count++] = (char*)"/proc/self/exe";
        arguments[count++] = (char*)"link-foreign";
        arguments[count++] = (char*)lanes;
    }
    else
    {
        arguments[count++] = (char*)foreign_options_test_linkers[linker];
    }
    arguments[count++] = (char*)"-o";
    arguments[count++] = output;
    bool ready = true;
    for (const char* at = words; ready && *at != 0;)
    {
        const uint64_t length = strcspn(at, " ");
        const uint64_t capacity = length + 2 * (strlen(test->directory) + test->interpreter.length) + 64;
        char* text = arena_push(arena, capacity, 1);
        ready = text != 0 && count + 1 < BUSTER_ARRAY_LENGTH(arguments);
        if (ready)
        {
            foreign_options_test_word(test, linker, at, length, text, capacity);
            arguments[count++] = text;
        }
        at += length + (at[length] == ' ' ? 1 : 0);
    }
    arguments[count] = 0;
    foreign_test_expect(&test->tally, ready, "make a line's arguments", words);
    const bool linked = ready && test_run(arguments, printed, errors) == 0;
    *messages = foreign_test_read(arena, errors);
    const String8 bytes = linked ? foreign_test_read(arena, output) : (String8){ 0 };
    foreign_test_expect(&test->tally, linked == (access(output, F_OK) == 0), "a refused line leaves no output, and another one does", words);
    return bytes;
}

// The symbols named `name` in the tables of type `type`, a letter each at `text`: G, W and L for a global, weak and local
// definition, U for an undefined symbol. *value is the last one's value. Returns how many there are.
static uint32_t foreign_options_test_symbols(String8 bytes, uint32_t type, const char* name, char* text, uint32_t capacity, uint64_t* value)
{
    uint32_t used = 0;
    Elf64_Ehdr elf = { 0 };
    const bool file = bytes.length >= sizeof(elf) && memcmp(bytes.pointer, ELFMAG, SELFMAG) == 0;
    if (file)
    {
        memcpy(&elf, bytes.pointer, sizeof(elf));
    }
    const bool sections = file && elf.e_shentsize == sizeof(Elf64_Shdr) && elf.e_shoff <= bytes.length && elf.e_shnum <= (bytes.length - elf.e_shoff) / sizeof(Elf64_Shdr);
    for (uint32_t s = 0; sections && s < elf.e_shnum; s += 1)
    {
        Elf64_Shdr table;
        Elf64_Shdr strings = { 0 };
        memcpy(&table, bytes.pointer + elf.e_shoff + (uint64_t)s * sizeof(table), sizeof(table));
        const bool wanted = table.sh_type == type && table.sh_link < elf.e_shnum && table.sh_offset <= bytes.length && table.sh_size <= bytes.length - table.sh_offset;
        if (wanted)
        {
            memcpy(&strings, bytes.pointer + elf.e_shoff + (uint64_t)table.sh_link * sizeof(strings), sizeof(strings));
        }
        const bool named = wanted && strings.sh_offset <= bytes.length && strings.sh_size <= bytes.length - strings.sh_offset;
        for (uint64_t i = 1; named && i < table.sh_size / sizeof(Elf64_Sym); i += 1)
        {
            Elf64_Sym symbol;
            memcpy(&symbol, bytes.pointer + table.sh_offset + i * sizeof(symbol), sizeof(symbol));
            const uint8_t binding = ELF64_ST_BIND(symbol.st_info);
            if (symbol.st_name < strings.sh_size && strncmp(bytes.pointer + strings.sh_offset + symbol.st_name, name, strings.sh_size - symbol.st_name) == 0 && used + 1 < capacity)
            {
                text[used] = symbol.st_shndx == SHN_UNDEF ? 'U' : binding == STB_LOCAL ? 'L' : binding == STB_WEAK ? 'W' : 'G';
                used += 1;
                *value = symbol.st_value;
            }
        }
    }
    text[used] = 0;
    return used;
}

// A line and what each linker makes of it: the symbols `name` of its .symtab, a slash and those of its .dynsym
// (foreign_options_test_symbols), or a refusal for `message`.
#define BUSTER_FOREIGN_OPTIONS_TEST_REFUSED "refused"
#define BUSTER_FOREIGN_OPTIONS_TEST_UNRUN "unrun"
typedef struct ForeignOptionsTestCase ForeignOptionsTestCase;
struct ForeignOptionsTestCase
{
    const char* words;
    const char* name;
    // By ForeignOptionsTestLinker; null for this linker's own.
    const char* expected[FOREIGN_OPTIONS_TEST_LINKERS];
    // What a refusal says: null for "required symbol `NAME' not defined".
    const char* message;
};

static const ForeignOptionsTestCase foreign_options_test_cases[] = {
    // #6638: a required name brings in the archive's member that defines it, and only a global definition counts. lld makes
    // the reference alone, without the check.
    { "-static ?extra @start.o @extra.a", "extra", { "G/" }, 0 },
    { "-static ?extra @start.o @extra.o", "extra", { "G/" }, 0 },
    { "-static ?extra @start.o @local.o", "extra", { "refused", 0, "L/" }, 0 },
    { "-static ?extra @start.o @local.a", "extra", { "refused", 0, "/" }, 0 },
    { "-static ?extra @start.o @local.o @extra.a", "extra", { "LG/" }, 0 },
    { "-static ?extra @start.o", "extra", { "refused", 0, "/" }, 0 },
    { "-static ?extra ?missing @start.o @extra.a", "missing", { "refused", 0, "/" }, 0 },
    { "-static ?extra ?extra -u extra @start.o @extra.a", "extra", { "G/" }, 0 },
    { "-static --require-defined extra @start.o @extra.a", "extra", { "G/", 0, "unrun" }, 0 },
    // A version is a part of the name, and _end~V1 isn't the linker's _end.
    { "-static ?extra~V1 @start.o @extra.a", "extra@V1", { "refused", 0, "/" }, 0 },
    { "-static ?_end~V1 @start.o", "_end@V1", { "refused", 0, "/" }, 0 },
    // versioned.a defines extra@V1 and default.a extra@@V1, which is extra as well.
    { "-static ?extra~V1 @start.o @versioned.a", "impl", { "G/" }, 0 },
    { "-static ?extra~V1 @start.o @default.a", "impl", { "G/", 0, "/" }, 0 },
    { "-static ?extra @start.o @versioned.a", "impl", { "refused", 0, "/" }, "required symbol `extra' not defined" },
    { "-static ?extra @start.o @default.a", "impl", { "G/" }, 0 },
    { "-static ?extra~V2 @start.o @versioned.a", "impl", { "refused", 0, "/" }, "required symbol `extra@V2' not defined" },
    { "-shared --version-script=@one.map ?extra~V1 @start.o @versioned.a", "impl", { "G/G" }, 0 },
    { "-r ?extra~V1 @start.o @versioned.a", "impl", { "G/" }, 0 },
    { "-r ?extra @start.o @versioned.a", "impl", { "refused", 0, "/" }, "required symbol `extra' not defined" },
    // Where GNU ld differs: a name with a default version isn't looked for here, and -r's definition of one counts for the bare name.
    { "-static ?extra~~V1 @start.o @default.a", "impl", { "refused", "G/", "G/" }, "required symbol `extra@@V1' not defined" },
    { "-r ?extra @start.o @default.a", "impl", { "G/", "refused", "G/" }, "required symbol `extra' not defined" },
    { "-static ?extra @start.o @weak.a", "extra", { "W/" }, 0 },
    { "-static ?extra @start.o @hidden.a", "extra", { "L/", "unrun" }, 0 },
    { "-static ?extra @start.o @common.a", "extra", { "G/" }, 0 },
    { "-static ?extra @start.o @absolute.a", "extra", { "G/" }, 0 },
    { "-static ?extra --defsym=extra=7 @start.o", "extra", { "G/" }, 0 },
    { "-static ?extra --wrap=extra @start.o @extra.a", "extra", { "G/" }, 0 },
    { "-static ?_end ?__bss_start @start.o", "extra", { "/" }, 0 },
    // The linker's own names have a value in its own layout only: not in a script's or -r's, unless the script assigns them.
    { "-static ?_end @start.o", "_end", { "G/" }, 0 },
    { "-r ?_end @start.o", "_end", { "refused", 0, "/" }, 0 },
    { "-r ?_GLOBAL_OFFSET_TABLE_ @start.o", "_GLOBAL_OFFSET_TABLE_", { "refused", 0, "/" }, 0 },
    { "-r -T@relink.ld ?_end @start.o", "_end", { "refused", 0, "/" }, 0 },
    { "-r -T@relink-assign.ld ?_end ?end @start.o", "_end", { "G/" }, 0 },
    { "-r -T@relink-assign.ld ?_end ?end @start.o", "end", { "G/" }, 0 },
    { "-static -T@plain.ld ?_end @start.o", "_end", { "refused", 0, "/" }, 0 },
    { "-static -T@plain.ld ?__init_array_start @start.o", "__init_array_start", { "refused", 0, "unrun" }, 0 },
    { "-static -T@end.ld ?_end ?end @start.o", "_end", { "G/" }, 0 },
    { "-static -T@end.ld ?_end ?end @start.o", "end", { "G/" }, 0 },
    { "-shared -T@plain.ld ?_end @start.o", "_end", { "refused", 0, "/" }, 0 },
    { "-pie --dynamic-linker=% ?extra @start.o @extra.a", "extra", { "G/" }, 0 },
    { "-pie --dynamic-linker=% ?extra @start.o @local.o", "extra", { "refused", 0, "L/" }, 0 },
    { "-pie --dynamic-linker=% ?extra @start.o @libextra.so", "extra", { "U/U", 0, "/" }, 0 },
    { "-shared ?extra @start.o @extra.a", "extra", { "G/G" }, 0 },
    { "-shared ?extra @start.o @local.o", "extra", { "refused", 0, "L/" }, 0 },
    { "-r ?extra @start.o @extra.a", "extra", { "G/" }, 0 },
    { "-r ?extra @start.o @local.o", "extra", { "refused", 0, "L/" }, 0 },
    // It is a root of section GC, which drops a definition that nothing asks for.
    { "-static --gc-sections ?extra @start.o @extra.a", "extra", { "G/" }, 0 },
    { "-static --gc-sections ?extra @start.o @local.o", "extra", { "refused", 0, "/" }, 0 },
    { "-static --gc-sections @start.o @extra.o", "extra", { "/" }, 0 },
    // A script's layout defines some of the names: by an assignment, a PROVIDE or as the bounds of an output section.
    { "-static -T@assign.ld ?extra @start.o", "extra", { "G/" }, 0 },
    { "-static -T@provide.ld ?extra @start.o", "extra", { "G/" }, 0 },
    { "-static -T@plain.ld ?extra @start.o", "extra", { "refused", 0, "/" }, 0 },
    { "-static -T@plain.ld ?extra @start.o @extra.a", "extra", { "G/" }, 0 },
    { "-static -T@plain.ld ?__start_bound @start.o @bound.o", "__start_bound", { "G/" }, 0 },
    { "-static -T@renamed.ld ?__start_bound @start.o @bound.o", "__start_bound", { "refused", 0, "unrun" }, 0 },
    { "-r -T@relink-assign.ld ?extra @start.o", "extra", { "G/" }, 0 },
    { "-r -T@relink-provide.ld ?extra @start.o", "extra", { "G/" }, 0 },
    { "-r -T@relink.ld ?extra @start.o", "extra", { "refused", 0, "/" }, 0 },
    { "-r -T@relink-provide.ld ?extra~V1 @start.o", "extra@V1", { "refused", 0, "/" }, 0 },
    { "-r -T@relink.ld ?extra @start.o @extra.a", "extra", { "G/" }, 0 },

    // -u's name may stay undefined, unless something refers to it as well. GNU ld keeps it in .symtab, lld nowhere.
    { "-static -u extra @start.o @extra.a", "extra", { "G/" }, 0 },
    { "-static -u extra @start.o", "extra", { "/", "U/" }, 0 },
    { "-static -u extra @start.o @local.o", "extra", { "L/", "LU/" }, 0 },
    { "-static --gc-sections -u extra @start.o", "extra", { "/", "U/" }, 0 },
    { "-static -T@plain.ld -u extra @start.o", "extra", { "/", "U/" }, 0 },
    { "-pie --dynamic-linker=% -u extra @start.o", "extra", { "/", "U/" }, 0 },
    { "-shared -u extra @start.o", "extra", { "/", "U/" }, 0 },
    { "-shared -z defs -u extra @start.o", "extra", { "/", "U/" }, 0 },
    { "-r -u extra @start.o", "extra", { "U/", 0, "/" }, 0 },
    { "-static -u extra @reference.o", "extra", { "refused" }, "extra" },
    // Of an object's reference in a section that GC drops, nothing is left either.
    { "-static --gc-sections -u extra @start.o @dropped.o", "extra", { "/", "U/" }, 0 },
    { "-shared --gc-sections -z defs -u extra @start.o @dropped.o", "extra", { "refused" }, "extra" },

    // --defsym's name brings in no member that defines it as well, but a symbol whose place it takes does.
    { "-static --defsym=extra=7 @start.o @member.a", "beside", { "/" }, 0 },
    { "-static --defsym=extra=7 @start.o @member.a", "extra", { "G/" }, 0 },
    { "-static --defsym=other=extra @start.o @member.a", "beside", { "G/" }, 0 },
    { "-static --defsym=other=extra @start.o", "extra", { "refused" }, "extra" },
    // -E exports it, whether a member defines it as well or not.
    { "-pie --dynamic-linker=% -E --defsym=extra=7 @start.o @member.a", "extra", { "G/G" }, 0 },
    { "-pie --dynamic-linker=% -E --defsym=other=_start @start.o", "other", { "G/G" }, 0 },

    // A partial link has an entry only by -e: the default one neither brings in a member nor hides a reference to it.
    { "-r @extra.o @start.a", "_start", { "/" }, 0 },
    { "-r -e _start @extra.o @start.a", "_start", { "G/" }, 0 },
    { "-r @caller.o", "_start", { "U/" }, 0 },
    { "-static @extra.o @start.a", "_start", { "G/" }, 0 },

    // The needed libraries' references are checked, and --no-undefined-version doesn't turn that on again.
    { "-pie --dynamic-linker=% @start.o @libuse.so", "hidden", { "refused" }, "hidden" },
    { "-pie --dynamic-linker=% --allow-shlib-undefined --no-undefined-version @start.o @libuse.so", "hidden", { "/" }, 0 },

    // #6640: a needed library can't refer to a definition that isn't exported.
    { "-pie --dynamic-linker=% -u hidden @start.o @libhide.a @libuse.so", "hidden", { "G/G" }, 0 },
    { "-pie --dynamic-linker=% -u hidden --exclude-libs=other.a:libhide.a @start.o @libhide.a @libuse.so", "hidden", { "refused" }, "hidden" },
    // Nor does an archive's name with a version get into an executable's exports.
    { "-pie --dynamic-linker=% -E --version-script=@one.map -u extra~V1 @start.o @versioned.a", "extra", { "G/G", "/G" }, 0 },
    { "-pie --dynamic-linker=% -E --version-script=@one.map -u extra~V1 --exclude-libs=other.a:versioned.a @start.o @versioned.a", "extra", { "L/", "/" }, 0 },
    { "-pie --dynamic-linker=% -E --version-script=@one.map -u extra --exclude-libs=ALL @start.o @default.a", "extra", { "L/", "/", "/" }, 0 },
    { "-shared --version-script=@one.map -u extra~V1 --exclude-libs=versioned.a @start.o @versioned.a", "extra", { "L/", "/" }, 0 },
};

static void foreign_options_test_case(ForeignOptionsTest* test, const ForeignOptionsTestCase* row)
{
    char required[96];
    snprintf(required, sizeof(required), "required symbol `%s' not defined", row->name);
    const char* const message = row->message != 0 ? row->message : required;
    String8 one_lane = { 0 };
    // This linker twice, on one lane and on three.
    for (uint32_t run = 0; run < test->linkers + 1; run += 1)
    {
        const uint64_t saved = test->arena->length;
        const ForeignOptionsTestLinker linker = run < 2 ? FOREIGN_OPTIONS_TEST_OURS : (ForeignOptionsTestLinker)(run - 1);
        const char* const expected = row->expected[linker] != 0 ? row->expected[linker] : row->expected[FOREIGN_OPTIONS_TEST_OURS];
        const bool refused = strcmp(expected, BUSTER_FOREIGN_OPTIONS_TEST_REFUSED) == 0;
        if (strcmp(expected, BUSTER_FOREIGN_OPTIONS_TEST_UNRUN) != 0)
        {
            String8 messages = { 0 };
            const String8 bytes = foreign_options_test_link(test, linker, run == 0 ? "--lanes=1" : "--lanes=3", row->words, &messages);
            char found[40] = "refused";
            uint64_t value = 0;
            if (bytes.length != 0)
            {
                char symbols[16];
                char exports[16];
                foreign_options_test_symbols(bytes, SHT_SYMTAB, row->name, symbols, sizeof(symbols), &value);
                foreign_options_test_symbols(bytes, SHT_DYNSYM, row->name, exports, sizeof(exports), &value);
                snprintf(found, sizeof(found), "%s/%s", symbols, exports);
            }
            char detail[512];
            snprintf(detail, sizeof(detail), "%s %s: %s, expected %s", foreign_options_test_linkers[linker], row->words, found, expected);
            foreign_test_expect(&test->tally, strcmp(found, expected) == 0, "a line's symbols", detail);
            foreign_test_expect(&test->tally, !refused || foreign_driver_test_contains(messages, message), "a refusal names the symbol", detail);
            foreign_test_expect(&test->tally, run != 1 || foreign_driver_test_same(one_lane, bytes) || refused, "one lane and three write the same bytes", detail);
            one_lane = run == 0 ? bytes : one_lane;
        }
        if (run != 0)
        {
            arena_pop_to(test->arena, saved);
        }
    }
}

// --exclude-libs' lists over libhide.a and libshow.a: which of their names stay exported.
static const struct
{
    const char* list;
    const char* exported;
    // lld's, where it isn't GNU ld's.
    const char* lld;
} foreign_options_test_excluded[] = {
    { "other.a:libhide.a", "shown", 0 },
    { "other.a,libhide.a", "shown", 0 },
    { "a,b,c,d,e,f,g,h,i,j,k,l,m,libhide.a", "shown", 0 },
    { "a:b:c:d:e:f:g:h:i:j:k:l:m:libhide.a", "shown", 0 },
    { "a:b,c:libhide.a,d", "shown", 0 },
    { "libhide.a:", "shown", 0 },
    { "::libhide.a,,d", "shown", 0 },
    { "libhide.a:libshow.a", "", 0 },
    { "other.a:ALL", "", 0 },
    { "ALL:other.a", "", 0 },
    { "ALL", "", 0 },
    { "all", "hidden hidden_data shown", 0 },
    { ":", "hidden hidden_data shown", 0 },
    { "", "hidden hidden_data shown", 0 },
    { "libhide.a;libshow.a", "hidden hidden_data shown", 0 },
    { "hide", "hidden hidden_data shown", 0 },
    // An archive's path isn't its name. GNU ld takes the name without .a as well.
    { "@libhide.a", "hidden hidden_data shown", 0 },
    { "libhide", "shown", "hidden hidden_data shown" },
};

static void foreign_options_test_exclude(ForeignOptionsTest* test, const char* list, const char* exported, const char* lld)
{
    static const char* const names[] = { "hidden", "hidden_data", "shown" };
    // A library, and an executable that exports what it can; the list after '=' and in a word of its own.
    static const char* const kinds[] = { "-shared", "-pie --dynamic-linker=% -E @start.o" };
    for (uint32_t run = 0; run < 4 * test->linkers; run += 1)
    {
        const uint64_t saved = test->arena->length;
        const ForeignOptionsTestLinker linker = (ForeignOptionsTestLinker)(run / 4);
        const bool apart = (run & 1) != 0;
        const uint64_t capacity = strlen(list) + 256;
        char* words = arena_push(test->arena, capacity, 1);
        foreign_test_expect(&test->tally, words != 0, "room for an --exclude-libs line", 0);
        // An empty word can't be written in a line of words.
        if (words != 0 && !(apart && list[0] == 0))
        {
            snprintf(words, capacity, "%s --exclude-libs%c%s --whole-archive @libhide.a @libshow.a", kinds[run / 2 % 2], apart ? ' ' : '=', list);
            String8 messages = { 0 };
            const String8 bytes = foreign_options_test_link(test, linker, "--lanes=1", words, &messages);
            char found[64] = "refused";
            uint64_t used = 0;
            for (uint32_t n = 0; bytes.length != 0 && n < BUSTER_ARRAY_LENGTH(names); n += 1)
            {
                char letters[8];
                uint64_t value = 0;
                found[used] = 0;
                if (foreign_options_test_symbols(bytes, SHT_DYNSYM, names[n], letters, sizeof(letters), &value) != 0)
                {
                    used += (uint64_t)snprintf(found + used, sizeof(found) - used, "%s%s", used != 0 ? " " : "", names[n]);
                }
            }
            const char* const expected = linker == FOREIGN_OPTIONS_TEST_LLD && lld != 0 ? lld : exported;
            char detail[320];
            snprintf(detail, sizeof(detail), "%s %.160s: '%s', expected '%s'", foreign_options_test_linkers[linker], words, found, expected);
            foreign_test_expect(&test->tally, strcmp(found, expected) == 0, "--exclude-libs' exports", detail);
        }
        arena_pop_to(test->arena, saved);
    }
}

// Two spellings of one line, which every linker that takes the second has to link into the same bytes as the first: `others`
// has a g for GNU ld and an l for lld.
static const struct
{
    const char* first;
    const char* second;
    const char* others;
} foreign_options_test_spellings[] = {
    { "-shared --emit-relocs", "-shared -emit-relocs", "gl" },
    { "-static --emit-relocs", "-static -emit-relocs", "gl" },
    { "-shared --exclude-libs=ALL --whole-archive @libhide.a", "-shared -exclude-libs=ALL --whole-archive @libhide.a", "gl" },
    { "-shared --exclude-libs=ALL --whole-archive @libhide.a", "-shared -exclude-libs ALL --whole-archive @libhide.a", "gl" },
    { "-static --require-defined=extra", "-static -require-defined=extra", "g" },
    { "-static --require-defined=extra", "-static -require-defined extra", "g" },
    { "-shared --dynamic-list=@one.list @dropped.o", "-shared -dynamic-list=@one.list @dropped.o", "gl" },
    { "-shared --dynamic-list=@one.list @dropped.o", "-shared -dynamic-list @one.list @dropped.o", "gl" },
    { "-static --entry=_start", "-static -entry _start", "gl" },
    { "-static --entry=_start", "-static -e_start", "gl" },
    { "-static --defsym=q=1", "-static -defsym=q=1", "gl" },
    { "-static --defsym=q=1", "-static -defsym q=1", "gl" },
    { "-static --wrap=q", "-static -wrap=q", "gl" },
    { "-static --discard-all", "-static -discard-all", "gl" },
    { "-static --allow-multiple-definition", "-static -allow-multiple-definition", "gl" },
    { "-static --section-start=.text=0x401000", "-static -section-start=.text=0x401000", "gl" },
    { "-static --trace", "-static -trace", "gl" },
    { "-static --print-map", "-static -print-map", "gl" },
    { "-static --cref", "-static -cref", "g" },
    { "-static --verbose", "-static -verbose", "gl" },
    { "-static --no-demangle", "-static -no-demangle", "gl" },
    { "-static --reduce-memory-overheads", "-static -reduce-memory-overheads", "g" },
    { "-static --hash-size=31", "-static -hash-size=31", "g" },
    { "-shared --no-eh-frame-hdr", "-shared -no-eh-frame-hdr", "gl" },
    // Not -u with the name ndefined-version, as GNU ld reads it.
    { "-shared --undefined-version", "-shared -undefined-version", "l" },
    { "-shared --no-undefined-version", "-shared -no-undefined-version", "gl" },
    { "--relocatable", "-relocatable", "gl" },
    { "-shared", "--shared", "gl" },
    { "-static", "--static", "gl" },
    { "-shared -Bsymbolic", "-shared --Bsymbolic", "gl" },
    { "-shared -Bstatic", "-shared --Bstatic", "gl" },
    { "-static -Ttext=0x401000", "-static --Ttext=0x401000", "gl" },
    // A value in a word of its own.
    { "-shared --hash-style=sysv", "-shared --hash-style sysv", "gl" },
    { "-static --orphan-handling=place", "-static --orphan-handling place", "gl" },
    { "-static --compress-debug-sections=none", "-static --compress-debug-sections none", "gl" },
    { "-static -T@plain.ld", "-static -script @plain.ld", "gl" },
};

static void foreign_options_test_spelling(ForeignOptionsTest* test, const char* first, const char* second, const char* others)
{
    static const char marks[FOREIGN_OPTIONS_TEST_LINKERS] = { 0, 'g', 'l' };
    for (uint32_t linker = 0; linker < test->linkers; linker += 1)
    {
        if (linker == FOREIGN_OPTIONS_TEST_OURS || strchr(others, marks[linker]) != 0)
        {
            const uint64_t saved = test->arena->length;
            const char* const spellings[2] = { first, second };
            String8 bytes[2] = { 0 };
            for (uint32_t s = 0; s < 2; s += 1)
            {
                char words[256];
                String8 messages = { 0 };
                snprintf(words, sizeof(words), "%s @start.o @extra.o", spellings[s]);
                bytes[s] = foreign_options_test_link(test, (ForeignOptionsTestLinker)linker, "--lanes=1", words, &messages);
            }
            char detail[256];
            snprintf(detail, sizeof(detail), "%s %s, %s", foreign_options_test_linkers[linker], first, second);
            foreign_test_expect(&test->tally, bytes[0].length != 0 && foreign_driver_test_same(bytes[0], bytes[1]), "two spellings of an option link alike", detail);
            arena_pop_to(test->arena, saved);
        }
    }
}

// A short option keeps the rest of a word that is no long option's name: -e's entry is the symbol `name`.
static void foreign_options_test_entry(ForeignOptionsTest* test, const char* words, const char* name)
{
    for (uint32_t linker = 0; linker < test->linkers; linker += 1)
    {
        const uint64_t saved = test->arena->length;
        String8 messages = { 0 };
        const String8 bytes = foreign_options_test_link(test, (ForeignOptionsTestLinker)linker, "--lanes=1", words, &messages);
        Elf64_Ehdr elf = { 0 };
        if (bytes.length >= sizeof(elf))
        {
            memcpy(&elf, bytes.pointer, sizeof(elf));
        }
        char letters[8];
        uint64_t value = 0;
        foreign_options_test_symbols(bytes, SHT_SYMTAB, name, letters, sizeof(letters), &value);
        char detail[256];
        snprintf(detail, sizeof(detail), "%s %s", foreign_options_test_linkers[linker], words);
        foreign_test_expect(&test->tally, value != 0 && elf.e_entry == value, "-e with a joined name starts at that symbol", detail);
        arena_pop_to(test->arena, saved);
    }
}

// The table by itself: each name with one dash and with two, alone and with a value, and words that no name is.
static void foreign_options_test_names(ForeignTestTally* tally)
{
    for (uint32_t at = LINKER_OPTION_VALUED_FLAG + 1; at < LINKER_OPTION_COUNT; at += 1)
    {
        const char* const name = linker_options_long_names[at];
        const uint8_t kind = linker_options_long_kinds[at];
        const bool flag = (kind & LINKER_OPTION_KIND) == LINKER_OPTION_FLAG;
        const bool one_dash = (kind & LINKER_OPTION_TWO_DASHES) == 0;
        for (uint32_t form = 0; form < 6; form += 1)
        {
            static const char* const formats[] = { "--%s", "-%s", "--%s=v=w", "-%s=v=w", "--%sx", "%s" };
            char word[96];
            snprintf(word, sizeof(word), formats[form], name);
            const LinkerOption option = linker_options_find(word);
            const bool valued = form == 2 || form == 3;
            const bool known = form < 4 && (one_dash || (form & 1) == 0);
            const LinkerOptionName expected = !known ? LINKER_OPTION_NONE : valued && flag ? LINKER_OPTION_VALUED_FLAG : (LinkerOptionName)at;
            const bool value = known && valued ? option.value != 0 && strcmp(option.value, "v=w") == 0 : option.value == 0;
            // A longer name may begin with this one and an x: none does.
            foreign_test_expect(tally, option.name == expected && value && option.argument == word, "a long option's word is found", word);
        }
    }
    static const char* const others[] = { "", "-", "--", "=", "-=", "--=", "-e", "-emit", "-emit_relocs", "-e=emit-relocs", "-lexclude-libs", "-uunique", "emit-relocs", "-output", "-orphan-handling=place" };
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(others); i += 1)
    {
        foreign_test_expect(tally, linker_options_find(others[i]).name == LINKER_OPTION_NONE, "another word is no long option", others[i]);
    }
}

// Writes the inputs, and the two libraries with this linker.
static bool foreign_options_test_inputs(ForeignOptionsTest* test)
{
    bool ready = true;
    for (uint32_t s = 0; ready && s < BUSTER_ARRAY_LENGTH(foreign_options_test_sources); s += 1)
    {
        ForeignTestPath source;
        ForeignTestPath object;
        ForeignTestPath archive;
        char text[768];
        const char* const name = foreign_options_test_sources[s].name;
        snprintf(source, sizeof(source), "%s/%s.S", test->directory, name);
        snprintf(object, sizeof(object), "%s/%s.o", test->directory, name);
        snprintf(archive, sizeof(archive), "%s/%s.a", test->directory, name);
        snprintf(text, sizeof(text), "%s.section .note.GNU-stack,\"\",@progbits\n", foreign_options_test_sources[s].text);
        char* members[] = { object };
        ready = foreign_driver_test_compile_c(&test->tally, "compile an options fixture", source, object, text, 0, 0) &&
                foreign_test_write_archive(archive, members, 1, false, test->arena);
    }
    for (uint32_t s = 0; ready && s < BUSTER_ARRAY_LENGTH(foreign_options_test_scripts); s += 1)
    {
        ForeignTestPath script;
        snprintf(script, sizeof(script), "%s/%s", test->directory, foreign_options_test_scripts[s].name);
        ready = foreign_test_write(script, foreign_options_test_scripts[s].text, strlen(foreign_options_test_scripts[s].text));
    }
    static const char* const libraries[][2] = { { "extra", "libextra.so" }, { "use", "libuse.so" } };
    for (uint32_t l = 0; ready && l < BUSTER_ARRAY_LENGTH(libraries); l += 1)
    {
        ForeignTestPath object;
        ForeignTestPath library;
        snprintf(object, sizeof(object), "%s/%s.o", test->directory, libraries[l][0]);
        snprintf(library, sizeof(library), "%s/%s", test->directory, libraries[l][1]);
        char* inputs[] = { object };
        ready = foreign_driver_test_link_shared(&test->tally, test->directory, libraries[l][0], library, inputs, 1);
    }
    foreign_test_expect(&test->tally, ready, "write the options' inputs", test->directory);
    return ready;
}

static bool foreign_options_test(const char* directory, Arena* arena, bool cross_check)
{
    const uint64_t saved = arena->length;
    Runtime runtime;
    const bool found = runtime_discover(&runtime, RUNTIME_KIND_DYNAMIC) == RUNTIME_ERROR_NONE && runtime.loader_path.length != 0;
    ForeignTestPath inputs;
    snprintf(inputs, sizeof(inputs), "%s/options", directory);
    ForeignOptionsTest test = {
        .tally = { .check = "foreign options" },
        .directory = inputs,
        .interpreter = runtime.loader_path,
        .arena = arena,
        .linkers = cross_check ? FOREIGN_OPTIONS_TEST_LINKERS : 1,
    };
    const bool made = found && mkdir(inputs, 0755) == 0;
    foreign_test_expect(&test.tally, made, "find the loader and make the options' directory", inputs);
    foreign_options_test_names(&test.tally);
    if (made && foreign_options_test_inputs(&test))
    {
        for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(foreign_options_test_cases); i += 1)
        {
            const uint64_t mark = arena->length;
            foreign_options_test_case(&test, &foreign_options_test_cases[i]);
            arena_pop_to(arena, mark);
        }
        for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(foreign_options_test_excluded); i += 1)
        {
            foreign_options_test_exclude(&test, foreign_options_test_excluded[i].list, foreign_options_test_excluded[i].exported, foreign_options_test_excluded[i].lld);
        }
        // More names than a line has arguments by far, and more than any table's first room.
        char list[5000 * 6 + 16];
        uint64_t used = 0;
        for (uint32_t i = 0; i < 5000; i += 1)
        {
            used += (uint64_t)snprintf(list + used, sizeof(list) - used, "%04u%c", i, i % 2 != 0 ? ',' : ':');
        }
        snprintf(list + used, sizeof(list) - used, "libhide.a");
        foreign_options_test_exclude(&test, list, "shown", 0);
        for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(foreign_options_test_spellings); i += 1)
        {
            foreign_options_test_spelling(&test, foreign_options_test_spellings[i].first, foreign_options_test_spellings[i].second, foreign_options_test_spellings[i].others);
        }
        foreign_options_test_entry(&test, "-static -emit_relocs @start.o @entries.o", "mit_relocs");
        foreign_options_test_entry(&test, "-static -emit-relocsx @start.o @entries.o", "mit-relocsx");
        // Refused by the word as given, where a short option would have taken the rest of it, and a flag's value.
        static const char* const refused[] = { "-unresolved-symbols=ignore-all", "-unique", "-undefined-glob=e*", "-enable-non-contiguous-regions", "-undefined-version=1",
                                               "-emit-relocs=1", "--gc-sections=1", "--icf=some", "--error-limit=0" };
        for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(refused); i += 1)
        {
            char words[128];
            char message[128];
            String8 messages = { 0 };
            snprintf(words, sizeof(words), "-shared %s @start.o", refused[i]);
            snprintf(message, sizeof(message), "invalid input option: %s\n", refused[i]);
            const String8 bytes = foreign_options_test_link(&test, FOREIGN_OPTIONS_TEST_OURS, "--lanes=1", words, &messages);
            foreign_test_expect(&test.tally, bytes.length == 0 && foreign_driver_test_contains(messages, message), "an option that isn't taken is refused by name", refused[i]);
        }
    }
    runtime_release(&runtime);
    arena_pop_to(arena, saved);
    return foreign_test_report(&test.tally);
}
