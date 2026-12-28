// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

//
// test-foreign-corpus: the foreign linker's differential corpus test (#86's "done when", and #394's output kinds). Each
// program of the corpus is compiled by each C compiler given (gcc and clang by default) at -O2, as their drivers compile
// a PIE by default, then linked from one command line by link-foreign (this executable, run as a process of its own), by
// lld and by mold: the GCC driver's crt objects and libraries around the program's objects and archives, as each kind of
// output (ForeignCorpusKind) has them: a dynamic PIE, a static executable (-static, with libc.a), a static PIE (GCC's
// -static-pie line) and a shared library of the program's library part (-shared, its sources compiled with -fPIC), which
// a PIE of the rest that lld links loads, by each linker's library in turn. The three outputs must:
//   - run alike: each run's exit status, standard output and standard errors, run as ./program from directories of the
//     same name, with the same arguments, input and environment;
//   - have the same symbols with the same sizes: .symtab's named entries, each one's name, binding, type, visibility,
//     size and whether it is defined, as a sorted multiset, but for bookkeeping (STT_FILE and STT_SECTION entries),
//     the names a linker defines for itself (foreign_corpus_synthesized), mold's labels with a '$' in them
//     (printf$plt), and __abi_tag, a crt object's symbol in the ABI note that link-foreign writes as a note of its own;
//   - agree on what readelf shows of the dynamic section: DT_NEEDED's libraries in order, DT_SONAME, DT_FLAGS_1's PIE,
//     whether DT_INIT, DT_FINI, DT_INIT_ARRAY and DT_FINI_ARRAY are there and the arrays' sizes;
//   - and of the versions: .dynsym's names, each with its version's name, whether it is defined and then whether that is
//     its default version, and for an import the library its version comes from, as a multiset;
//   - and of the relocations: each dynamic relocation that names a symbol, by the symbol's name and its class (a GOT
//     slot: GLOB_DAT, or the JUMP_SLOT that lld and mold give a call's slot, where link-foreign binds every import at
//     load with GLOB_DAT; a COPY; an R_X86_64_64; a TPOFF64; a DTPMOD64; a DTPOFF64), as a multiset, and the count of
//     relative relocations (RELATIVE ones and RELR's) against lld's.
// And link-foreign's output must come out byte for byte the same when it links on eight lanes, through the resolution's,
// the conversion's and the writer's lane paths, as on one. A static executable's IRELATIVE relocations are in
// .rela.iplt (GNU ld's place), lld's and mold's in .rela.dyn: the comparison reads both.
// What a reference linker writes as its own choice, where link-foreign's choice is lld's or GNU ld's and as valid, is
// counted and printed as documented rather than as a failure (foreign_corpus_reason): mold leaves a weak undefined
// name that nothing defines and that has no version out of .dynsym, binds the aliases it copies weakly, writes its own
// symbols local, and keeps a few GOT slots that lld and link-foreign relax, which changes its relative relocations.
// tests/linker/corpus_compare.c has the comparison. tests/linker/corpus_contents.c checks a part of every output's
// relocated fields against the inputs. Both are tried on copies with a fault planted.
//
// With --suite DIR [LINK...] the corpus is mold's benchmark suite, or another folder like it: each folder LINK in DIR, or
// each one named, has a response file `rsp` that a linker started there replays. The output of the buster-ld beside this
// executable must be the same on 1, 3 and all lanes, and stand the comparison with lld's and the contents check, which
// the other linkers' outputs get too. The outputs are of any size, so they go to a disk:
// a --directory in memory is refused.
//
// The corpus: two original programs always (C, of three translation units, an archive of two members it needs and one
// it doesn't, threads, thread-locals, libc's and libm's data and functions; and C++, of two translation units, with
// iostream, exceptions across them, RTTI, templates in COMDAT groups, inline variables and threads), both again with
// their debug sections compressed (-gz=zlib and -gz=zstd), and with
// --sqlite DIR the SQLite amalgamation's shell (sqlite3.c and shell.c), with --lua DIR Lua's interpreter (its library
// as an archive), with --self DIR this repository's compiler at DIR, compiled by clang alone, and with --llvm DIR an
// LLVM installation prefix at DIR (include/ and lib/ beside bin/), each with runs of its own. --compilers and
// --linkers choose others; --keep keeps the directory under --directory (TMPDIR or /tmp).

#include <tests/paths.h>
#include <dirent.h>
#include <linux/magic.h>
#include <sys/vfs.h>
#define BUSTER_FOREIGN_CORPUS_MAX_SOURCES 64
#define BUSTER_FOREIGN_CORPUS_MAX_ARGUMENTS 160
#define BUSTER_FOREIGN_CORPUS_RUN_SECONDS 120

typedef struct ForeignCorpusRun ForeignCorpusRun;
struct ForeignCorpusRun
{
    const char* arguments[6];
    const char* input;
};

typedef struct ForeignCorpusProgram ForeignCorpusProgram;
struct ForeignCorpusProgram
{
    const char* name;
    bool cxx;
    // The sources' directory, or 0 for the original fixtures (foreign_corpus_fixtures), which the test writes.
    const char* directory;
    // Linked directly, then in one archive after them, then the libraries.
    const char* sources[BUSTER_FOREIGN_CORPUS_MAX_SOURCES];
    const char* archived[BUSTER_FOREIGN_CORPUS_MAX_SOURCES];
    const char* flags[8];
    const char* libraries[8];
    // Compiled by these compilers alone (0 for every one given).
    const char* only_compiler;
    ForeignCorpusRun runs[8];
    // Its library part, for the shared kind: these sources (of `sources` and `archived`), compiled with -fPIC, make
    // libcorpus.so, which each linker links, and the others a PIE that lld links against it. None leaves the kind out.
    const char* library[BUSTER_FOREIGN_CORPUS_MAX_SOURCES];
    // The library part's version script, a file beside the sources, or 0 for none.
    const char* version_script;
    // The kinds left out, a bit per ForeignCorpusKind.
    uint32_t skipped;
};

// The kinds of output the corpus links (link-foreign's -pie, -static, -static -pie and -shared).
typedef enum ForeignCorpusKind
{
    FOREIGN_CORPUS_PIE,
    FOREIGN_CORPUS_STATIC,
    FOREIGN_CORPUS_STATIC_PIE,
    FOREIGN_CORPUS_SHARED,
    FOREIGN_CORPUS_KINDS,
} ForeignCorpusKind;

static const char* const foreign_corpus_kind_names[FOREIGN_CORPUS_KINDS] = {
    "pie",
    "static",
    "static-pie",
    "shared",
};

typedef struct ForeignCorpusFixture ForeignCorpusFixture;
struct ForeignCorpusFixture
{
    const char* file;
    const char* text;
};

static const ForeignCorpusFixture foreign_corpus_fixtures[] = {
    {
        .file = "corpus_main.c",
        .text = "#include <errno.h>\n#include <math.h>\n#include <pthread.h>\n#include <setjmp.h>\n#include <stdio.h>\n#include <stdlib.h>\n"
                "#include <string.h>\n#include <unistd.h>\n"
                "extern char** environ;\n"
                "extern int corpus_counter;\n"
                "extern const char* corpus_name(int);\n"
                "extern double corpus_scale(double);\n"
                "extern int corpus_shared_work(int);\n"
                "extern int corpus_in_data(const void*);\n"
                "extern void corpus_weak_hook(void) __attribute__((weak));\n"
                "extern int corpus_pick(int);\n"
                "extern int corpus_clone(int);\n"
                "int (*corpus_ifuncs[2])(int) = { corpus_pick, corpus_clone };\n"
                "int (*volatile corpus_picked)(int);\n"
                "struct corpus_entry { const char* name; long value; };\n"
                "static const struct corpus_entry corpus_entry_main __attribute__((used, section(\"corpus_registry\"))) = { \"main\", 3 };\n"
                "extern const struct corpus_entry __start_corpus_registry[], __stop_corpus_registry[];\n"
                "__thread int corpus_tls = 5;\n"
                "static __thread char corpus_tls_buffer[64];\n"
                "static jmp_buf corpus_jump;\n"
                "static int constructed;\n"
                "static int compare(const void* a, const void* b) { return strcmp(*(const char* const*)a, *(const char* const*)b); }\n"
                "static void* worker(void* argument) {\n"
                "    corpus_tls += (int)(long)argument;\n"
                "    snprintf(corpus_tls_buffer, sizeof(corpus_tls_buffer), \"t%d\", corpus_tls * 7);\n"
                "    return (void*)(long)strlen(corpus_tls_buffer);\n"
                "}\n"
                "__attribute__((constructor)) static void construct(void) { constructed = 17; }\n"
                "__attribute__((destructor)) static void destruct(void) { fputs(\"destructor\\n\", stdout); }\n"
                "int main(int argc, char** argv) {\n"
                "    const char* words[] = { \"pear\", \"apple\", \"fig\", \"kiwi\" };\n"
                "    qsort(words, 4, sizeof(words[0]), compare);\n"
                "    printf(\"sorted %s %s %s %s\\n\", words[0], words[1], words[2], words[3]);\n"
                "    pthread_t threads[3];\n"
                "    long total = 0;\n"
                "    for (long i = 0; i < 3; i += 1) pthread_create(&threads[i], 0, worker, (void*)(i + 1));\n"
                "    for (int i = 0; i < 3; i += 1) { void* r; pthread_join(threads[i], &r); total += (long)r; }\n"
                "    printf(\"threads %ld tls %d constructed %d\\n\", total, corpus_tls, constructed);\n"
                "    long table = 0;\n"
                "    for (const struct corpus_entry* e = __start_corpus_registry; e < __stop_corpus_registry; e += 1) table = table * 10 + e->value;\n"
                "    printf(\"table %ld %s\\n\", table, __start_corpus_registry[0].name);\n"
                "    errno = 0;\n"
                "    strtol(\"99999999999999999999999\", 0, 10);\n"
                "    printf(\"errno %d\\n\", errno == ERANGE);\n"
                "    volatile int jumped = 0;\n"
                "    if (setjmp(corpus_jump) == 0) { jumped = 1; longjmp(corpus_jump, 3); }\n"
                "    printf(\"name %s scale %.3f counter %d shared %d jumped %d\\n\", corpus_name(argc), corpus_scale(2.0), corpus_counter, corpus_shared_work(argc), jumped);\n"
                "    printf(\"in data %d %d\\n\", corpus_in_data(&constructed), corpus_in_data(&corpus_counter));\n"
                "    printf(\"weak %d env %d args %d %s\\n\", corpus_weak_hook == 0, environ != 0 && getenv(\"CORPUS_ENV\") != 0, argc, argc > 1 ? argv[1] : \"-\");\n"
                "    corpus_picked = corpus_pick;\n"
                "    printf(\"ifunc %d %d %d %d %d %d\\n\", corpus_pick(argc), corpus_picked(argc), corpus_clone(argc), corpus_ifuncs[0](argc), corpus_ifuncs[1](argc), corpus_ifuncs[0] == corpus_picked);\n"
                "    char line[128];\n"
                "    if (fgets(line, sizeof(line), stdin) != 0) printf(\"input %zu\\n\", strlen(line));\n"
                "    fflush(stdout);\n"
                "    fprintf(stderr, \"stderr %d\\n\", (int)sqrt(49.0 + argc));\n"
                "    return 3;\n"
                "}\n",
    },
    {
        .file = "corpus_counter.c",
        .text = "#include <string.h>\n"
                "struct corpus_entry { const char* name; long value; };\n"
                "static const struct corpus_entry corpus_entry_counter __attribute__((used, section(\"corpus_registry\"))) = { \"counter\", 5 };\n"
                "int corpus_counter = 41;\n"
                "extern char __data_start[] __attribute__((weak));\n"
                "int corpus_in_data(const void* p) { return __data_start != 0 && (const char*)p >= __data_start; }\n"
                // What the suite's link wraps the call of the function above with; nothing calls it otherwise.
                "int __wrap_corpus_in_data(const void* p) { return 1 - corpus_in_data(p); }\n"
                "static char corpus_table[4096];\n"
                "int corpus_shared_work(int n) { memset(corpus_table, n, sizeof(corpus_table)); int total = 0; for (unsigned i = 0; i < sizeof(corpus_table); i += 512) total += corpus_table[i]; return total; }\n"
                "static int corpus_pick_one(int x) { return x + 1; }\n"
                "static int (*corpus_pick_resolver(void))(int) { return corpus_pick_one; }\n"
                "int corpus_pick(int) __attribute__((ifunc(\"corpus_pick_resolver\")));\n",
    },
    {
        .file = "corpus_names.c",
        .text = "struct corpus_entry { const char* name; long value; };\n"
                "static const struct corpus_entry corpus_entry_names __attribute__((used, section(\"corpus_registry\"))) = { \"names\", 7 };\n"
                "const char* corpus_name(int n) { static const char* const names[] = { \"zero\", \"one\", \"two\", \"three\" }; return names[n & 3]; }\n"
                "__attribute__((target_clones(\"default\", \"avx2\"))) int corpus_clone(int x) { return x * 3; }\n",
    },
    {
        // Data alone: clang writes a line table for it and no other debug information, and GNU as neither.
        .file = "corpus_table.S",
        .text = ".section .rodata\n.globl corpus_table\n.type corpus_table, @object\n.size corpus_table, 24\n.balign 8\ncorpus_table:\n.quad 1, 2, 3\n"
                ".section .note.GNU-stack,\"\",@progbits\n",
    },
    {
        // Nothing in it has a name that other files see, so its debug information is all that says where it is.
        .file = "corpus_quiet.c",
        .text = "static volatile int quiet;\n__attribute__((constructor)) static void corpus_quiet(void) { quiet += 1; }\n",
    },
    {
        .file = "corpus_scale.c",
        // In the library, which alone is compiled as position-independent code that isn't a PIE's, a name at two versions.
        .text = "#include <math.h>\ndouble corpus_scale(double x) { return pow(x, 1.5) + sin(x) + cbrt(x * 4.0); }\n"
                "#if defined(__PIC__) && !defined(__PIE__)\n"
                "int corpus_twice_old(int x) { return x + x + 1; }\n"
                "int corpus_twice_new(int x) { return x + x; }\n"
                "__asm__(\".symver corpus_twice_old,corpus_twice@CORPUS_1\\n.symver corpus_twice_new,corpus_twice@@CORPUS_2\\n\");\n"
                "#endif\n",
    },
    {
        .file = "corpus.versions",
        .text = "CORPUS_1 { global: corpus_counter; corpus_shared_work; corpus_in_data; corpus_pick; corpus_name; corpus_twice; local: *; };\n"
                "CORPUS_2 { global: corpus_scale; corpus_clone; corpus_twice; } CORPUS_1;\n",
    },
    {
        .file = "corpus_unused.c",
        .text = "int corpus_unused(void) { return 5; }\n",
    },
    {
        .file = "corpus_shapes.cpp",
        .text = "#include <iostream>\n#include <map>\n#include <memory>\n#include <stdexcept>\n#include <string>\n#include <thread>\n#include <typeinfo>\n#include <vector>\n"
                "struct Shape { virtual ~Shape() = default; virtual double area() const = 0; virtual std::string name() const { return \"shape\"; } };\n"
                "struct Square : Shape { double s; explicit Square(double s) : s(s) {} double area() const override { return s * s; } std::string name() const override { return \"square\"; } };\n"
                "struct Circle : Shape { double r; explicit Circle(double r) : r(r) {} double area() const override { return 3.25 * r * r; } };\n"
                "template <typename T> struct Registry { static inline std::map<std::string, T> entries; };\n"
                "inline int corpus_inline_counter = 3;\n"
                "template <typename T> T total(const std::vector<std::unique_ptr<Shape>>& shapes) { T t = 0; for (auto& s : shapes) t += static_cast<T>(s->area()); return t; }\n"
                "int corpus_throw(int x);\n"
                "int corpus_registered();\n"
                "int main(int argc, char** argv) {\n"
                "    std::vector<std::unique_ptr<Shape>> shapes;\n"
                "    shapes.push_back(std::make_unique<Square>(2.0));\n"
                "    shapes.push_back(std::make_unique<Circle>(1.0));\n"
                "    std::cout << \"total \" << total<double>(shapes) << ' ' << total<int>(shapes) << ' ' << shapes[0]->name() << ' ' << shapes[1]->name() << '\\n';\n"
                "    std::cout << \"rtti \" << (dynamic_cast<Square*>(shapes[0].get()) != nullptr) << (dynamic_cast<Square*>(shapes[1].get()) != nullptr) << ' ' << (typeid(*shapes[1]) == typeid(Circle)) << '\\n';\n"
                "    try { corpus_throw(argc); } catch (const std::runtime_error& e) { std::cout << \"caught \" << e.what() << '\\n'; }\n"
                "    Registry<int>::entries[\"main\"] = argc;\n"
                "    int threaded = 0;\n"
                "    std::thread worker([&threaded] { threaded = corpus_inline_counter * 14; });\n"
                "    worker.join();\n"
                "    std::cout << \"registered \" << corpus_registered() << \" threaded \" << threaded << '\\n';\n"
                "    std::cerr << \"done \" << argv[0][0] << '\\n';\n"
                "    return 0;\n"
                "}\n",
    },
    {
        .file = "corpus_throw.cpp",
        .text = "#include <map>\n#include <stdexcept>\n#include <string>\n"
                "template <typename T> struct Registry { static inline std::map<std::string, T> entries; };\n"
                "inline int corpus_inline_counter = 3;\n"
                "struct Guard { std::string s; ~Guard() { s.clear(); } };\n"
                "int corpus_throw(int x) { Guard g{ \"guard\" }; if (x > 0) throw std::runtime_error(\"boom \" + std::to_string(x)); return x; }\n"
                "int corpus_registered() { Registry<int>::entries[\"throw\"] = corpus_inline_counter; return (int)Registry<int>::entries.size(); }\n",
    },    {
        .file = "corpus_llvm_main.cpp",
        .text = "#include \"llvm/Demangle/Demangle.h\"\n"
                "#include <cstdio>\n"
                "#include <iostream>\n"
                "extern char** environ;\n"
                "int corpus_llvm_work(int);\n"
                "int main(int argc, char** argv)\n"
                "{\n"
                "    int result = corpus_llvm_work(argc == 1 ? 41 : 42);\n"
                "    char* demangled = llvm::itaniumDemangle(\"_Z3foov\");\n"
                "    std::cout << \"llvm result \" << result << \" demangle \" << (demangled != nullptr ? demangled : \"null\") << \" env \" << (environ != nullptr && environ[0] != nullptr)\n"
                "              << \" stream \" << (stdout != nullptr) << \" argc \" << argc << \" arg \" << (argc > 1 ? argv[1] : \"-\") << \"\\n\";\n"
                "    return 3;\n"
                "}\n"
    },
    {
        .file = "corpus_llvm_work.cpp",
        .text = "#include \"llvm/Bitcode/BitcodeReader.h\"\n"
                "#include \"llvm/Bitcode/BitcodeWriter.h\"\n"
                "#include \"llvm/ExecutionEngine/ExecutionEngine.h\"\n"
                "#include \"llvm/ExecutionEngine/MCJIT.h\"\n"
                "#include \"llvm/IR/LegacyPassManager.h\"\n"
                "#include \"llvm/IR/Module.h\"\n"
                "#include \"llvm/IR/Verifier.h\"\n"
                "#include \"llvm/IRReader/IRReader.h\"\n"
                "#include \"llvm/MC/TargetRegistry.h\"\n"
                "#include \"llvm/Object/ObjectFile.h\"\n"
                "#include \"llvm/Pass.h\"\n"
                "#include \"llvm/Support/CodeGen.h\"\n"
                "#include \"llvm/Support/FileSystem.h\"\n"
                "#include \"llvm/Support/MemoryBuffer.h\"\n"
                "#include \"llvm/Support/SourceMgr.h\"\n"
                "#include \"llvm/Support/TargetSelect.h\"\n"
                "#include \"llvm/Support/raw_ostream.h\"\n"
                "#include \"llvm/Target/TargetMachine.h\"\n"
                "#include \"llvm/TargetParser/Host.h\"\n"
                "#include \"llvm/TargetParser/Triple.h\"\n"
                "#include \"llvm/Transforms/Scalar.h\"\n"
                "#include <iostream>\n"
                "static const char* corpus_llvm_source = \"define i32 @f(i32 %x) { entry: %r = add i32 %x, 1 ret i32 %r }\";\n"
                "// Parses corpus_llvm_source, verifies and reassociates it, writes and rereads its bitcode, emits an object file\n"
                "// with the native target machine, reads that object back, and JIT-compiles the function with MCJIT, calling it\n"
                "// with x. Returns the call's result, printing the bitcode and object sizes and the object's symbol count.\n"
                "int corpus_llvm_work(int x)\n"
                "{\n"
                "    llvm::InitializeNativeTarget();\n"
                "    llvm::InitializeNativeTargetAsmPrinter();\n"
                "    llvm::InitializeNativeTargetAsmParser();\n"
                "    llvm::LLVMContext context;\n"
                "    llvm::SMDiagnostic error;\n"
                "    auto buffer = llvm::MemoryBuffer::getMemBuffer(corpus_llvm_source);\n"
                "    auto module = llvm::parseIR(*buffer, error, context);\n"
                "    if (!module)\n"
                "    {\n"
                "        std::cout << \"llvm parse failed\\n\";\n"
                "        return -1;\n"
                "    }\n"
                "    llvm::verifyModule(*module, &llvm::errs());\n"
                "    {\n"
                "        llvm::legacy::PassManager passes;\n"
                "        passes.add(llvm::createReassociatePass());\n"
                "        passes.run(*module);\n"
                "    }\n"
                "    std::string bits;\n"
                "    {\n"
                "        llvm::raw_string_ostream stream(bits);\n"
                "        llvm::WriteBitcodeToFile(*module, stream);\n"
                "    }\n"
                "    auto reread = llvm::parseBitcodeFile(llvm::MemoryBufferRef(bits, \"bits\"), context);\n"
                "    if (!reread)\n"
                "    {\n"
                "        std::cout << \"llvm bitcode reread failed\\n\";\n"
                "        return -1;\n"
                "    }\n"
                "    auto object_module = std::move(*reread);\n"
                "    llvm::Triple triple(llvm::sys::getDefaultTargetTriple());\n"
                "    std::string target_error;\n"
                "    const llvm::Target* target = llvm::TargetRegistry::lookupTarget(triple, target_error);\n"
                "    llvm::TargetOptions options;\n"
                "    std::unique_ptr<llvm::TargetMachine> machine(\n"
                "        target->createTargetMachine(triple, \"generic\", \"\", options, llvm::Reloc::PIC_, llvm::CodeModel::Small, llvm::CodeGenOptLevel::Default));\n"
                "    object_module->setTargetTriple(triple);\n"
                "    object_module->setDataLayout(machine->createDataLayout());\n"
                "    {\n"
                "        std::error_code ignored;\n"
                "        llvm::raw_fd_ostream stream(\"corpus-llvm-object.o\", ignored);\n"
                "        llvm::legacy::PassManager passes;\n"
                "        machine->addPassesToEmitFile(passes, stream, nullptr, llvm::CodeGenFileType::ObjectFile);\n"
                "        passes.run(*object_module);\n"
                "    }\n"
                "    auto object_buffer = llvm::MemoryBuffer::getFile(\"corpus-llvm-object.o\");\n"
                "    std::string object = object_buffer ? (*object_buffer.get()).getBuffer().str() : std::string();\n"
                "    auto object_file = llvm::object::ObjectFile::createObjectFile(llvm::MemoryBufferRef(object, \"obj.o\"));\n"
                "    long symbols = object_file ? (long)std::distance((*object_file)->symbols().begin(), (*object_file)->symbols().end()) : -1L;\n"
                "    auto engine = llvm::EngineBuilder(std::move(object_module)).setEngineKind(llvm::EngineKind::JIT).create();\n"
                "    long result = -1;\n"
                "    if (engine)\n"
                "    {\n"
                "        engine->finalizeObject();\n"
                "        auto address = engine->getFunctionAddress(\"f\");\n"
                "        if (address != 0)\n"
                "        {\n"
                "            result = (long)((int (*)(int))(uintptr_t)address)(x);\n"
                "        }\n"
                "    }\n"
                "    std::cout << \"llvm bits \" << bits.size() << \" object \" << object.size() << \" symbols \" << symbols << \"\\n\";\n"
                "    return (int)result;\n"
                "}\n"
    },
    {
        .file = "corpus_llvm_clang_main.cpp",
        .text = "#include <iostream>\n"
                "int corpus_llvm_clang_work();\n"
                "int main(int argc, char** argv)\n"
                "{\n"
                "    std::cout << \"clang diagnostics \" << corpus_llvm_clang_work() << \" argc \" << argc << \" arg \" << (argc > 1 ? argv[1] : \"-\") << \"\\n\";\n"
                "    return 3;\n"
                "}\n"
    },
    {
        .file = "corpus_llvm_clang_work.cpp",
        .text = "#include \"clang-c/Index.h\"\n"
                "#include <cstring>\n"
                "static const char corpus_llvm_clang_source[] = \"int corpus_llvm_value = 41;\\nint corpus_llvm_fn(int x) { return x + corpus_llvm_value; }\\n\";\n"
                "// Parses that source in memory with libclang's C API and returns the number of diagnostics, or -1 if there is no\n"
                "// translation unit.\n"
                "int corpus_llvm_clang_work()\n"
                "{\n"
                "    CXIndex index = clang_createIndex(0, 0);\n"
                "    CXUnsavedFile file = { \"corpus_llvm_input.cpp\", corpus_llvm_clang_source, strlen(corpus_llvm_clang_source) };\n"
                "    const char* arguments[] = { \"-x\", \"c++\", \"-std=c++17\" };\n"
                "    CXTranslationUnit unit = nullptr;\n"
                "    CXErrorCode code = clang_parseTranslationUnit2(index, \"corpus_llvm_input.cpp\", arguments, 3, &file, 1, CXTranslationUnit_None, &unit);\n"
                "    int result = -1;\n"
                "    if (code == CXError_Success && unit != nullptr)\n"
                "    {\n"
                "        result = clang_getNumDiagnostics(unit);\n"
                "        clang_disposeTranslationUnit(unit);\n"
                "    }\n"
                "    clang_disposeIndex(index);\n"
                "    return result;\n"
                "}\n"
    },
    {
        .file = "corpus_llvm_support_main.cpp",
        .text = "#include <iostream>\n"
                "int corpus_llvm_support_work(int);\n"
                "int main(int argc, char** argv)\n"
                "{\n"
                "    std::cout << \"llvm-support result \" << corpus_llvm_support_work(argc == 1 ? 1 : 2) << \" argc \" << argc << \" arg \" << (argc > 1 ? argv[1] : \"-\") << \"\\n\";\n"
                "    return 3;\n"
                "}\n"
    },
    {
        .file = "corpus_llvm_support_work.cpp",
        .text = "#include \"llvm/Demangle/Demangle.h\"\n"
                "#include \"llvm/Support/JSON.h\"\n"
                "#include \"llvm/Support/MemoryBuffer.h\"\n"
                "#include \"llvm/Support/Path.h\"\n"
                "#include \"llvm/Support/raw_ostream.h\"\n"
                "#include <iostream>\n"
                "// Reads a fixed in-memory buffer as JSON, takes its n (and its path's stem into the output), demangles a fixed name\n"
                "// with libLLVMDemangle's archives. Returns n + x.\n"
                "int corpus_llvm_support_work(int x)\n"
                "{\n"
                "    auto buffer = llvm::MemoryBuffer::getMemBuffer(\"{\\\"n\\\": 41}\");\n"
                "    auto parsed = llvm::json::parse(buffer->getBuffer());\n"
                "    if (!parsed)\n"
                "    {\n"
                "        std::cout << \"llvm-support json failed\\n\";\n"
                "        return -1;\n"
                "    }\n"
                "    llvm::json::Object* object = parsed->getAsObject();\n"
                "    auto number = object != nullptr ? (*object)[llvm::json::ObjectKey(\"n\")].getAsInteger() : std::optional<int64_t>(std::nullopt);\n"
                "    llvm::errs() << \"llvm-support errs \" << buffer->getBufferSize() << \" \" << llvm::sys::path::stem(\"corpus_llvm_input.cpp\") << \"\\n\";\n"
                "    char* demangled = llvm::itaniumDemangle(\"_Z3foov\");\n"
                "    std::cout << \"llvm-support demangle \" << (demangled != nullptr ? demangled : \"null\") << \"\\n\";\n"
                "    return (number.has_value() ? (int)*number : -1) + x;\n"
                "}\n"
    },
};

// The names a linker defines for itself, which each defines its own way: each in the regular symbol table, or not, of
// its own visibility (GNU ld's linker script, lld's reserved symbols, mold's synthetic ones).
static bool foreign_corpus_synthesized(const char* name)
{
    static const char* const names[] = {
        "_DYNAMIC", "_GLOBAL_OFFSET_TABLE_", "__GNU_EH_FRAME_HDR", "__ehdr_start", "__executable_start", "_end", "end", "_edata", "edata", "_etext",
        "etext", "__etext", "__bss_start", "__init_array_start", "__init_array_end", "__fini_array_start", "__fini_array_end", "__preinit_array_start",
        "__preinit_array_end", "_PROCEDURE_LINKAGE_TABLE_", "_TLS_MODULE_BASE_", "__rela_iplt_start", "__rela_iplt_end", "__abi_tag",
    };
    bool result = strchr(name, '$') != 0;
    for (uint32_t i = 0; !result && i < BUSTER_ARRAY_LENGTH(names); i += 1)
    {
        result = strcmp(names[i], name) == 0;
    }
    return result;
}

enum
{
    FOREIGN_CORPUS_NOTICED = 16,
};

// The parts of an operation that the contents check's planted faults change (foreign_corpus_planted_contents).
typedef enum ForeignCorpusPart
{
    FOREIGN_CORPUS_PART_REGISTER,
    FOREIGN_CORPUS_PART_CALL,
    FOREIGN_CORPUS_PART_BEFORE,
    FOREIGN_CORPUS_PART_RELATIVE,
    FOREIGN_CORPUS_PART_SYMBOLIC,
    FOREIGN_CORPUS_PARTS,
} ForeignCorpusPart;

typedef struct ForeignCorpus ForeignCorpus;
struct ForeignCorpus
{
    char directory[BUSTER_FOREIGN_TEST_PATH_BYTES];
    const char* self;
    const char* compilers[4];
    uint32_t compiler_count;
    const char* linkers[4];
    uint32_t linker_count;
    ForeignTestSystem system;
    // Each kind's crt objects, by RuntimeObject, as GCC's driver gives them (empty for none): the PIE's are
    // runtime.c's, and the others beside them, as GCC installs them (crt1.o and rcrt1.o beside Scrt1.o, crtbeginT.o and
    // crtend.o beside crtbeginS.o).
    char objects[FOREIGN_CORPUS_KINDS][RUNTIME_OBJECTS][BUSTER_FOREIGN_TEST_PATH_BYTES];
    ForeignTestTally tally;
    // By the kind of field, in how many programs a wrong value in a skipped one showed (foreign_corpus_planted_skips).
    uint32_t noticed[FOREIGN_CORPUS_NOTICED];
    // How many outputs had a line table that stands alone (foreign_corpus_planted_contents).
    uint32_t tables;
    // Which whole debug sections some output had to be left out or changed, a bit each (foreign_corpus_planted_debug).
    uint32_t debug_cases;
    // How many sets of .debug_aranges were cut (foreign_corpus_planted_sets).
    uint32_t cut_sets;
    // In how many outputs a definition's name and an import's were changed (foreign_corpus_planted_names).
    uint32_t names[2];
    // How many outputs had each of these parts to change.
    uint32_t parts[FOREIGN_CORPUS_PARTS];
    uint32_t jobs;
    Arena* arena;
};

// `path`'s directory, with `name` in it, into `result`.
static void foreign_corpus_beside(char* result, const char* path, const char* name)
{
    const char* slash = strrchr(path, '/');
    const int length = slash != 0 ? (int)(slash - path) : 0;
    snprintf(result, BUSTER_FOREIGN_TEST_PATH_BYTES, "%.*s%s%s", length, path, slash != 0 ? "/" : "", name);
}

static void foreign_corpus_objects(ForeignCorpus* corpus)
{
    for (uint32_t kind = 0; kind < FOREIGN_CORPUS_KINDS; kind += 1)
    {
        memcpy(corpus->objects[kind], corpus->system.objects, sizeof(corpus->system.objects));
    }
    const char* start = corpus->system.objects[RUNTIME_OBJECT_START];
    foreign_corpus_beside(corpus->objects[FOREIGN_CORPUS_STATIC][RUNTIME_OBJECT_START], start, "crt1.o");
    foreign_corpus_beside(corpus->objects[FOREIGN_CORPUS_STATIC][RUNTIME_OBJECT_BEGIN], corpus->system.objects[RUNTIME_OBJECT_BEGIN], "crtbeginT.o");
    foreign_corpus_beside(corpus->objects[FOREIGN_CORPUS_STATIC][RUNTIME_OBJECT_END], corpus->system.objects[RUNTIME_OBJECT_END], "crtend.o");
    foreign_corpus_beside(corpus->objects[FOREIGN_CORPUS_STATIC_PIE][RUNTIME_OBJECT_START], start, "rcrt1.o");
    corpus->objects[FOREIGN_CORPUS_SHARED][RUNTIME_OBJECT_START][0] = 0;
}

static void foreign_corpus_append(char** arguments, uint32_t* count, const char* argument)
{
    if (*count + 1 < BUSTER_FOREIGN_CORPUS_MAX_ARGUMENTS)
    {
        arguments[*count] = (char*)argument;
        *count += 1;
        arguments[*count] = 0;
    }
}

// Runs each command line of `lines` (each null-terminated), at most `jobs` at once, each one's output and errors into
// its own files named after `logs[i]`: whether every one exited with status 0.
static bool foreign_corpus_spawn_all(char*** lines, char** logs, uint32_t count, uint32_t jobs)
{
    bool result = true;
    pid_t running[64] = { 0 };
    uint32_t started = 0;
    uint32_t active = 0;
    jobs = jobs == 0 ? 1 : jobs > BUSTER_ARRAY_LENGTH(running) ? BUSTER_ARRAY_LENGTH(running) : jobs;
    while (started < count || active != 0)
    {
        while (started < count && active < jobs)
        {
            char output[BUSTER_FOREIGN_TEST_PATH_BYTES + 16];
            char errors[BUSTER_FOREIGN_TEST_PATH_BYTES + 16];
            snprintf(output, sizeof(output), "%s.out", logs[started]);
            snprintf(errors, sizeof(errors), "%s.err", logs[started]);
            posix_spawn_file_actions_t actions;
            pid_t child = 0;
            const bool spawned = posix_spawn_file_actions_init(&actions) == 0 &&
                                 posix_spawn_file_actions_addopen(&actions, 1, output, O_WRONLY | O_CREAT | O_TRUNC, 0644) == 0 &&
                                 posix_spawn_file_actions_addopen(&actions, 2, errors, O_WRONLY | O_CREAT | O_TRUNC, 0644) == 0 &&
                                 posix_spawnp(&child, lines[started][0], &actions, 0, lines[started], environ) == 0;
            posix_spawn_file_actions_destroy(&actions);
            result = result && spawned;
            for (uint32_t slot = 0; spawned && slot < BUSTER_ARRAY_LENGTH(running); slot += 1)
            {
                if (running[slot] == 0)
                {
                    running[slot] = child;
                    active += 1;
                    slot = BUSTER_ARRAY_LENGTH(running);
                }
            }
            started += 1;
        }
        if (active != 0)
        {
            int status = 0;
            const pid_t done = waitpid(-1, &status, 0);
            for (uint32_t slot = 0; done > 0 && slot < BUSTER_ARRAY_LENGTH(running); slot += 1)
            {
                if (running[slot] == done)
                {
                    running[slot] = 0;
                    active -= 1;
                    result = result && WIFEXITED(status) && WEXITSTATUS(status) == 0;
                }
            }
            active = done < 0 ? 0 : active;
        }
    }
    return result;
}

// A program's run: ./program with `run`'s arguments and input from `directory`, its output and errors into files beside
// it named after `stem`, and with `library`, its shared library found in `directory` too; its exit status, or -1.
static int foreign_corpus_execute(const char* directory, const ForeignCorpusRun* run, const char* stem, bool library)
{
    char input[BUSTER_FOREIGN_TEST_PATH_BYTES + 32];
    char output[BUSTER_FOREIGN_TEST_PATH_BYTES + 32];
    char errors[BUSTER_FOREIGN_TEST_PATH_BYTES + 32];
    snprintf(input, sizeof(input), "%s/%s.in", directory, stem);
    snprintf(output, sizeof(output), "%s/%s.out", directory, stem);
    snprintf(errors, sizeof(errors), "%s/%s.err", directory, stem);
    const char* text = run->input != 0 ? run->input : "";
    char* arguments[8] = { (char*)"./program" };
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(run->arguments) && run->arguments[i] != 0; i += 1)
    {
        arguments[i + 1] = (char*)run->arguments[i];
    }
    char* environment[] = { (char*)"CORPUS_ENV=1", (char*)"LANG=C", (char*)"LC_ALL=C", (char*)"PATH=/usr/bin:/bin", (char*)"HOME=/nonexistent",
                            library ? (char*)"LD_LIBRARY_PATH=." : 0, 0 };
    int result = -1;
    posix_spawn_file_actions_t actions;
    if (foreign_test_write(input, text, strlen(text)) && posix_spawn_file_actions_init(&actions) == 0)
    {
        pid_t child = 0;
        const bool ready = posix_spawn_file_actions_addopen(&actions, 0, input, O_RDONLY, 0) == 0 &&
                           posix_spawn_file_actions_addopen(&actions, 1, output, O_WRONLY | O_CREAT | O_TRUNC, 0644) == 0 &&
                           posix_spawn_file_actions_addopen(&actions, 2, errors, O_WRONLY | O_CREAT | O_TRUNC, 0644) == 0 &&
                           posix_spawn_file_actions_addchdir_np(&actions, directory) == 0;
        if (ready && posix_spawn(&child, "./program", &actions, 0, arguments, environment) == 0)
        {
            int status = 0;
            pid_t waited = 0;
            const struct timespec pause = { .tv_sec = 0, .tv_nsec = 2000000 };
            for (uint64_t ticks = 0; waited == 0 && ticks < 500ull * BUSTER_FOREIGN_CORPUS_RUN_SECONDS; ticks += 1)
            {
                waited = waitpid(child, &status, WNOHANG);
                if (waited == 0)
                {
                    nanosleep(&pause, 0);
                }
            }
            if (waited == 0)
            {
                kill(child, SIGKILL);
                waitpid(child, &status, 0);
            }
            else if (waited == child)
            {
                result = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
            }
        }
        posix_spawn_file_actions_destroy(&actions);
    }
    return result;
}

// The link of one program by one linker into `output`, as `kind`: the GCC driver's line for it around the objects and
// archives (a shared library's are the program's library part); `lanes`, link-foreign's lanes option. lld and mold get
// the options that describe what link-foreign writes anyway: a build ID, .eh_frame_hdr, .gnu.hash, and imports bound
// at load under RELRO. The linker "buster-incremental" is link-foreign with --incremental's slack slots (#5397).
static bool foreign_corpus_link(ForeignCorpus* corpus, const ForeignCorpusProgram* program, const char* linker, const char* lanes, ForeignCorpusKind kind,
                                char* const* inputs, uint32_t input_count, const char* output, const char* log)
{
    char* arguments[BUSTER_FOREIGN_CORPUS_MAX_ARGUMENTS] = { 0 };
    uint32_t count = 0;
    const bool incremental = strcmp(linker, "buster-incremental") == 0;
    const bool ours = incremental || strcmp(linker, "buster") == 0;
    const bool static_kind = kind == FOREIGN_CORPUS_STATIC || kind == FOREIGN_CORPUS_STATIC_PIE;
    foreign_corpus_append(arguments, &count, ours ? "/proc/self/exe" : linker);
    if (ours)
    {
        foreign_corpus_append(arguments, &count, "link-foreign");
        foreign_corpus_append(arguments, &count, lanes);
    }
    if (incremental)
    {
        foreign_corpus_append(arguments, &count, "--incremental");
    }
    static const char* const kind_options[FOREIGN_CORPUS_KINDS][6] = {
        [FOREIGN_CORPUS_PIE] = { "-pie" },
        [FOREIGN_CORPUS_STATIC] = { "-static" },
        [FOREIGN_CORPUS_STATIC_PIE] = { "-static", "-pie", "--no-dynamic-linker", "-z", "text" },
        [FOREIGN_CORPUS_SHARED] = { "-shared", "-soname", "libcorpus.so" },
    };
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(kind_options[kind]) && kind_options[kind][i] != 0; i += 1)
    {
        foreign_corpus_append(arguments, &count, kind_options[kind][i]);
    }
    char version_script[BUSTER_FOREIGN_TEST_PATH_BYTES + 64];
    if (kind == FOREIGN_CORPUS_SHARED && program->version_script != 0)
    {
        snprintf(version_script, sizeof(version_script), "%s/%s", corpus->directory, program->version_script);
        foreign_corpus_append(arguments, &count, "--version-script");
        foreign_corpus_append(arguments, &count, version_script);
    }
    // The files it loads, which the comparison reads (foreign_corpus_loaded).
    foreign_corpus_append(arguments, &count, "--trace");
    foreign_corpus_append(arguments, &count, "-o");
    foreign_corpus_append(arguments, &count, output);
    if (kind == FOREIGN_CORPUS_PIE)
    {
        foreign_corpus_append(arguments, &count, ours ? "--dynamic-linker" : "-dynamic-linker");
        foreign_corpus_append(arguments, &count, "/lib64/ld-linux-x86-64.so.2");
    }
    if (!ours)
    {
        static const char* const options[] = { "--hash-style=gnu", "--build-id", "--eh-frame-hdr", "-z", "now", "-z", "relro" };
        for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(options); i += 1)
        {
            foreign_corpus_append(arguments, &count, options[i]);
        }
    }
    for (uint32_t i = 0; i < RUNTIME_OBJECT_END; i += 1)
    {
        if (corpus->objects[kind][i][0] != 0)
        {
            foreign_corpus_append(arguments, &count, corpus->objects[kind][i]);
        }
    }
    for (uint32_t i = 0; i < input_count; i += 1)
    {
        foreign_corpus_append(arguments, &count, inputs[i]);
    }
    for (uint32_t d = 0; d < 3; d += 1)
    {
        foreign_corpus_append(arguments, &count, corpus->system.directories[d]);
    }
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(program->libraries) && program->libraries[i] != 0; i += 1)
    {
        foreign_corpus_append(arguments, &count, program->libraries[i]);
    }
    // GCC's driver's libraries: g++'s -lstdc++ -lm before them, and libgcc and libc around them, as an archive group in a
    // static link.
    static const char* const c_libraries[] = { "-lgcc", "--as-needed", "-lgcc_s", "--no-as-needed", "-lc", "-lgcc", "--as-needed", "-lgcc_s", "--no-as-needed" };
    static const char* const cxx_libraries[] = { "-lstdc++", "-lm", "-lgcc_s", "-lgcc", "-lc", "-lgcc_s", "-lgcc" };
    static const char* const static_libraries[] = { "--start-group", "-lgcc", "-lgcc_eh", "-lc", "--end-group" };
    if (static_kind && program->cxx)
    {
        foreign_corpus_append(arguments, &count, "-lstdc++");
        foreign_corpus_append(arguments, &count, "-lm");
    }
    const char* const* libraries = static_kind ? static_libraries : program->cxx ? cxx_libraries : c_libraries;
    const uint32_t library_count = static_kind ? BUSTER_ARRAY_LENGTH(static_libraries) : program->cxx ? BUSTER_ARRAY_LENGTH(cxx_libraries) : BUSTER_ARRAY_LENGTH(c_libraries);
    for (uint32_t i = 0; i < library_count; i += 1)
    {
        foreign_corpus_append(arguments, &count, libraries[i]);
    }
    for (uint32_t i = RUNTIME_OBJECT_END; i < RUNTIME_OBJECTS; i += 1)
    {
        foreign_corpus_append(arguments, &count, corpus->objects[kind][i]);
    }
    char* logs[] = { (char*)log };
    char** lines[] = { arguments };
    return foreign_corpus_spawn_all(lines, logs, 1, 1);
}

// Builds the program's objects with `compiler` (and its archive), in `directory`: their paths in `inputs`, how many.
static uint32_t foreign_corpus_build(ForeignCorpus* corpus, const ForeignCorpusProgram* program, const char* compiler, const char* directory, char** inputs)
{
    Arena* arena = corpus->arena;
    char** lines[2 * BUSTER_FOREIGN_CORPUS_MAX_SOURCES];
    char* logs[2 * BUSTER_FOREIGN_CORPUS_MAX_SOURCES];
    uint32_t count = 0;
    uint32_t input_count = 0;
    char* members[BUSTER_FOREIGN_CORPUS_MAX_SOURCES];
    uint32_t member_count = 0;
    bool built = true;
    for (uint32_t part = 0; built && part < 2; part += 1)
    {
        const char* const* sources = part == 0 ? program->sources : program->archived;
        for (uint32_t i = 0; built && i < BUSTER_FOREIGN_CORPUS_MAX_SOURCES && sources[i] != 0; i += 1)
        {
            char** line = BUSTER_ARENA_PUSH_ARRAY(arena, char*, BUSTER_FOREIGN_CORPUS_MAX_ARGUMENTS);
            char* source = arena_push(arena, BUSTER_FOREIGN_TEST_PATH_BYTES, 1);
            char* object = arena_push(arena, BUSTER_FOREIGN_TEST_PATH_BYTES, 1);
            char* log = arena_push(arena, BUSTER_FOREIGN_TEST_PATH_BYTES, 1);
            built = line != 0 && source != 0 && object != 0 && log != 0;
            if (built)
            {
                const char* base = strrchr(sources[i], '/') != 0 ? strrchr(sources[i], '/') + 1 : sources[i];
                snprintf(source, BUSTER_FOREIGN_TEST_PATH_BYTES, "%s/%s", program->directory != 0 ? program->directory : corpus->directory, sources[i]);
                snprintf(object, BUSTER_FOREIGN_TEST_PATH_BYTES, "%s/%s.o", directory, base);
                snprintf(log, BUSTER_FOREIGN_TEST_PATH_BYTES, "%s/%s.compile", directory, base);
                uint32_t n = 0;
                const uint64_t length = strlen(base);
                const bool cxx = length > 4 && strcmp(base + length - 4, ".cpp") == 0;
                const char* driver = cxx ? (strcmp(compiler, "gcc") == 0 ? "g++" : strcmp(compiler, "clang") == 0 ? "clang++" : compiler) : compiler;
                foreign_corpus_append(line, &n, driver);
                foreign_corpus_append(line, &n, "-c");
                foreign_corpus_append(line, &n, "-O2");
                for (uint32_t f = 0; f < BUSTER_ARRAY_LENGTH(program->flags) && program->flags[f] != 0; f += 1)
                {
                    foreign_corpus_append(line, &n, program->flags[f]);
                }
                foreign_corpus_append(line, &n, source);
                foreign_corpus_append(line, &n, "-o");
                foreign_corpus_append(line, &n, object);
                lines[count] = line;
                logs[count] = log;
                count += 1;
                if (part == 0)
                {
                    inputs[input_count] = object;
                    input_count += 1;
                }
                else
                {
                    members[member_count] = object;
                    member_count += 1;
                }
            }
        }
    }
    built = built && foreign_corpus_spawn_all(lines, logs, count, corpus->jobs);
    if (built && member_count != 0)
    {
        char** line = BUSTER_ARENA_PUSH_ARRAY(arena, char*, BUSTER_FOREIGN_CORPUS_MAX_ARGUMENTS);
        char* archive = arena_push(arena, BUSTER_FOREIGN_TEST_PATH_BYTES, 1);
        char* log = arena_push(arena, BUSTER_FOREIGN_TEST_PATH_BYTES, 1);
        built = line != 0 && archive != 0 && log != 0;
        if (built)
        {
            snprintf(archive, BUSTER_FOREIGN_TEST_PATH_BYTES, "%s/libcorpus.a", directory);
            snprintf(log, BUSTER_FOREIGN_TEST_PATH_BYTES, "%s/archive", directory);
            uint32_t n = 0;
            foreign_corpus_append(line, &n, "ar");
            foreign_corpus_append(line, &n, "rcs");
            foreign_corpus_append(line, &n, archive);
            for (uint32_t m = 0; m < member_count; m += 1)
            {
                foreign_corpus_append(line, &n, members[m]);
            }
            char** lines_archive[] = { line };
            char* logs_archive[] = { log };
            built = foreign_corpus_spawn_all(lines_archive, logs_archive, 1, 1);
            inputs[input_count] = archive;
            input_count += 1;
        }
    }
    return built ? input_count : 0;
}

// Whether source `source` is one of the program's library part.
static bool foreign_corpus_in_library(const ForeignCorpusProgram* program, const char* source)
{
    bool result = false;
    for (uint32_t i = 0; !result && i < BUSTER_FOREIGN_CORPUS_MAX_SOURCES && program->library[i] != 0; i += 1)
    {
        result = strcmp(program->library[i], source) == 0;
    }
    return result;
}

// The shared kind's inputs, after foreign_corpus_build: the library part compiled again with -fPIC, as
// <directory>/pic-<source>.o, into `library` (their count into *library_count), and the objects of the other sources,
// which foreign_corpus_build made, into `executable` (their count into *executable_count). Whether it compiled.
static bool foreign_corpus_build_library(ForeignCorpus* corpus, const ForeignCorpusProgram* program, const char* compiler, const char* directory, char** library,
                                         uint32_t* library_count, char** executable, uint32_t* executable_count)
{
    Arena* arena = corpus->arena;
    char** lines[2 * BUSTER_FOREIGN_CORPUS_MAX_SOURCES];
    char* logs[2 * BUSTER_FOREIGN_CORPUS_MAX_SOURCES];
    uint32_t count = 0;
    bool built = true;
    *library_count = 0;
    *executable_count = 0;
    for (uint32_t part = 0; built && part < 2; part += 1)
    {
        const char* const* sources = part == 0 ? program->sources : program->archived;
        for (uint32_t i = 0; built && i < BUSTER_FOREIGN_CORPUS_MAX_SOURCES && sources[i] != 0; i += 1)
        {
            const char* base = strrchr(sources[i], '/') != 0 ? strrchr(sources[i], '/') + 1 : sources[i];
            char* object = arena_push(arena, BUSTER_FOREIGN_TEST_PATH_BYTES, 1);
            built = object != 0;
            const bool pic = built && foreign_corpus_in_library(program, sources[i]);
            if (built && !pic)
            {
                snprintf(object, BUSTER_FOREIGN_TEST_PATH_BYTES, "%s/%s.o", directory, base);
                executable[*executable_count] = object;
                *executable_count += 1;
            }
            else if (built)
            {
                char** line = BUSTER_ARENA_PUSH_ARRAY(arena, char*, BUSTER_FOREIGN_CORPUS_MAX_ARGUMENTS);
                char* source = arena_push(arena, BUSTER_FOREIGN_TEST_PATH_BYTES, 1);
                char* log = arena_push(arena, BUSTER_FOREIGN_TEST_PATH_BYTES, 1);
                built = line != 0 && source != 0 && log != 0;
                if (built)
                {
                    snprintf(source, BUSTER_FOREIGN_TEST_PATH_BYTES, "%s/%s", program->directory != 0 ? program->directory : corpus->directory, sources[i]);
                    snprintf(object, BUSTER_FOREIGN_TEST_PATH_BYTES, "%s/pic-%s.o", directory, base);
                    snprintf(log, BUSTER_FOREIGN_TEST_PATH_BYTES, "%s/pic-%s.compile", directory, base);
                    uint32_t n = 0;
                    const uint64_t length = strlen(base);
                    const bool cxx = length > 4 && strcmp(base + length - 4, ".cpp") == 0;
                    const char* driver = cxx ? (strcmp(compiler, "gcc") == 0 ? "g++" : strcmp(compiler, "clang") == 0 ? "clang++" : compiler) : compiler;
                    foreign_corpus_append(line, &n, driver);
                    foreign_corpus_append(line, &n, "-c");
                    foreign_corpus_append(line, &n, "-O2");
                    foreign_corpus_append(line, &n, "-fPIC");
                    for (uint32_t f = 0; f < BUSTER_ARRAY_LENGTH(program->flags) && program->flags[f] != 0; f += 1)
                    {
                        foreign_corpus_append(line, &n, program->flags[f]);
                    }
                    foreign_corpus_append(line, &n, source);
                    foreign_corpus_append(line, &n, "-o");
                    foreign_corpus_append(line, &n, object);
                    lines[count] = line;
                    logs[count] = log;
                    count += 1;
                    library[*library_count] = object;
                    *library_count += 1;
                }
            }
        }
    }
    return built && *library_count != 0 && foreign_corpus_spawn_all(lines, logs, count, corpus->jobs);
}

#include <tests/linker/corpus_compare.c>
#include <tests/linker/corpus_contents.c>

// The kinds of field that the contents check skips: thread-local ones, those to merged strings, constants and other sections
// without a sure place, and those to names without one definition. For each kind that the program has, a wrong value in one
// of its fields has to change what the program does, in its first run: its status, or what it prints. So a kind that no
// program of the corpus would notice shows. `good` is link-foreign's program, whose fields `coverage` lists.
_Static_assert(FOREIGN_CORPUS_FIELD_KINDS <= FOREIGN_CORPUS_NOTICED, "a count for each kind");

static void foreign_corpus_planted_skips(ForeignCorpus* corpus, const ForeignCorpusProgram* program, const char* base, String8 good, const ForeignCorpusCoverage* coverage, const char* detail)
{
    Arena* arena = corpus->arena;
    char place[BUSTER_FOREIGN_TEST_PATH_BYTES + 64];
    char path[BUSTER_FOREIGN_TEST_PATH_BYTES + 96];
    snprintf(place, sizeof(place), "%s/planted", base);
    snprintf(path, sizeof(path), "%s/program", place);
    const bool made = mkdir(place, 0755) == 0;
    for (uint32_t kind = FOREIGN_CORPUS_FIELDS; made && kind < FOREIGN_CORPUS_FIELD_DEBUG_SKIPPED; kind += 1)
    {
        const uint64_t mark = arena->length;
        const uint64_t count = coverage->kinds[kind] < FOREIGN_CORPUS_SKIPPED ? coverage->kinds[kind] : FOREIGN_CORPUS_SKIPPED;
        char* copy = count != 0 ? arena_push(arena, good.length, 64) : 0;
        String8 right[2] = { 0 };
        int right_status = 0;
        uint64_t noticed = 0;
        uint64_t tried = 0;
        // First the program as it is, then with one wrong field after another until one shows.
        for (uint64_t i = 0; copy != 0 && noticed == 0 && i <= count; i += 1)
        {
            memcpy(copy, good.pointer, good.length);
            if (i != 0)
            {
                uint32_t value = 0;
                memcpy(&value, copy + coverage->skipped[kind][i - 1], sizeof(value));
                value += 8;
                memcpy(copy + coverage->skipped[kind][i - 1], &value, sizeof(value));
                tried += 1;
            }
            unlink(path);
            const bool written = foreign_test_write(path, copy, good.length) && chmod(path, 0755) == 0;
            const int status = written ? foreign_corpus_execute(place, &program->runs[0], "planted", false) : -1;
            char printed[BUSTER_FOREIGN_TEST_PATH_BYTES + 96];
            snprintf(printed, sizeof(printed), "%s/planted.out", place);
            const String8 output = foreign_test_read(arena, printed);
            snprintf(printed, sizeof(printed), "%s/planted.err", place);
            const String8 errors = foreign_test_read(arena, printed);
            if (i == 0)
            {
                right[0] = output;
                right[1] = errors;
                right_status = status;
            }
            const bool same = status == right_status && output.length == right[0].length && errors.length == right[1].length && memcmp(output.pointer, right[0].pointer, output.length) == 0 &&
                              memcmp(errors.pointer, right[1].pointer, errors.length) == 0;
            noticed = same ? 0 : i;
        }
        char what[BUSTER_FOREIGN_TEST_PATH_BYTES + 160];
        snprintf(what, sizeof(what), "%s: %s, %" PRIu64 " of %" PRIu64 " tried", detail, foreign_corpus_field_names[kind], tried, coverage->kinds[kind]);
        if (count != 0)
        {
            corpus->noticed[kind] += noticed != 0 ? 1 : 0;
            printf("    planted in a skipped field, %s: %s\n", what, noticed != 0 ? "the program notices" : "nothing shows");
        }
        arena_pop_to(arena, mark);
    }
}

// One kind of one program's output, built by one compiler: linked by every linker in <directory>/<kind>/<linker>, run
// and compared. `inputs` are the program's objects and archive; for the shared kind, `library` is its library part
// compiled with -fPIC, which each linker links into libcorpus.so, and `executable` the rest, which the first reference
// linker links into a PIE against its own library, run from each linker's directory with that linker's.
static void foreign_corpus_kind(ForeignCorpus* corpus, const ForeignCorpusProgram* program, const char* directory, const char* detail, ForeignCorpusKind kind,
                                char** inputs, uint32_t input_count, char** library, uint32_t library_count, char** executable, uint32_t executable_count)
{
    Arena* arena = corpus->arena;
    const bool shared = kind == FOREIGN_CORPUS_SHARED;
    char base[BUSTER_FOREIGN_TEST_PATH_BYTES + 32];
    char what[BUSTER_FOREIGN_TEST_PATH_BYTES + 64];
    snprintf(base, sizeof(base), "%s/%s", directory, foreign_corpus_kind_names[kind]);
    snprintf(what, sizeof(what), "%s, %s", detail, foreign_corpus_kind_names[kind]);
    const bool made = mkdir(base, 0755) == 0;
    foreign_test_expect(&corpus->tally, made, "make the kind's directory", what);
    const char* linkers[5] = { "buster" };
    for (uint32_t l = 0; l < corpus->linker_count; l += 1)
    {
        linkers[l + 1] = corpus->linkers[l];
    }
    const char* output_name = shared ? "libcorpus.so" : "program";
    char* const* link_inputs = shared ? library : inputs;
    const uint32_t link_count = shared ? library_count : input_count;
    String8 files[5] = { 0 };
    ForeignCorpusLoaded loaded[5] = { 0 };
    bool linked[5] = { false };
    for (uint32_t l = 0; made && l <= corpus->linker_count; l += 1)
    {
        char place[BUSTER_FOREIGN_TEST_PATH_BYTES + 64];
        char output[BUSTER_FOREIGN_TEST_PATH_BYTES + 96];
        char log[BUSTER_FOREIGN_TEST_PATH_BYTES + 96];
        snprintf(place, sizeof(place), "%s/%s", base, linkers[l]);
        snprintf(output, sizeof(output), "%s/%s", place, output_name);
        snprintf(log, sizeof(log), "%s/link", place);
        linked[l] = mkdir(place, 0755) == 0 && foreign_corpus_link(corpus, program, linkers[l], "--lanes=1", kind, link_inputs, link_count, output, log);
        char linked_what[BUSTER_FOREIGN_TEST_PATH_BYTES + 96];
        snprintf(linked_what, sizeof(linked_what), "%s, linked by %s", what, linkers[l]);
        foreign_test_expect(&corpus->tally, linked[l], "link the corpus program", linked_what);
        files[l] = linked[l] ? foreign_corpus_map(output) : (String8){ 0 };
        char trace[BUSTER_FOREIGN_TEST_PATH_BYTES + 112];
        snprintf(trace, sizeof(trace), "%s.out", log);
        loaded[l] = linked[l] ? foreign_corpus_loaded(trace, 0, arena) : (ForeignCorpusLoaded){ 0 };
    }
    // link-foreign on eight lanes, the resolution's, the conversion's and the writer's lane paths: the same bytes.
    if (linked[0])
    {
        char place[BUSTER_FOREIGN_TEST_PATH_BYTES + 64];
        char output[BUSTER_FOREIGN_TEST_PATH_BYTES + 96];
        char log[BUSTER_FOREIGN_TEST_PATH_BYTES + 96];
        snprintf(place, sizeof(place), "%s/buster-lanes", base);
        snprintf(output, sizeof(output), "%s/%s", place, output_name);
        snprintf(log, sizeof(log), "%s/link", place);
        const bool laned = mkdir(place, 0755) == 0 && foreign_corpus_link(corpus, program, "buster", "--lanes=8", kind, link_inputs, link_count, output, log);
        const String8 file = laned ? foreign_corpus_map(output) : (String8){ 0 };
        const bool same = file.pointer != 0 && file.length == files[0].length && memcmp(file.pointer, files[0].pointer, file.length) == 0;
        foreign_test_expect(&corpus->tally, same, "link-foreign writes the same bytes on eight lanes as on one", what);
        foreign_corpus_unmap(file);
    }
    // link-foreign --incremental (#5397), whose slack slots must stay their own atoms' when the writer reorders the
    // atoms: a slot that moved to a .init_array atom put null entries there, which the startup called. Its runs must be
    // link-foreign's own.
    bool incremental = false;
    if (linked[0] && !shared)
    {
        char place[BUSTER_FOREIGN_TEST_PATH_BYTES + 64];
        char output[BUSTER_FOREIGN_TEST_PATH_BYTES + 96];
        char log[BUSTER_FOREIGN_TEST_PATH_BYTES + 96];
        snprintf(place, sizeof(place), "%s/buster-incremental", base);
        snprintf(output, sizeof(output), "%s/%s", place, output_name);
        snprintf(log, sizeof(log), "%s/link", place);
        incremental = mkdir(place, 0755) == 0 && foreign_corpus_link(corpus, program, "buster-incremental", "--lanes=1", kind, link_inputs, link_count, output, log);
        foreign_test_expect(&corpus->tally, incremental, "link the corpus program with --incremental", what);
        // And there must be slack: an --incremental link that reserves none is the plain link's bytes (#5843).
        const DynamicTestImage plain_image = foreign_corpus_image(files[0]);
        const DynamicTestImage slack_image = foreign_corpus_image(incremental ? foreign_test_read(arena, output) : (String8){ 0 });
        const Elf64_Shdr* plain_text = dynamic_test_section(&plain_image, ".text");
        const Elf64_Shdr* slack_text = dynamic_test_section(&slack_image, ".text");
        foreign_test_expect(&corpus->tally, plain_text != 0 && slack_text != 0 && slack_text->sh_size >= plain_text->sh_size + 256, "--incremental reserves slack in .text", what);
    }
    // The shared kind's PIE, against the first reference linker's library, in every linker's directory.
    bool runnable = linked[0];
    if (shared && linked[0] && corpus->linker_count != 0 && linked[1])
    {
        char reference[BUSTER_FOREIGN_TEST_PATH_BYTES + 64];
        char search[BUSTER_FOREIGN_TEST_PATH_BYTES + 72];
        char program_path[BUSTER_FOREIGN_TEST_PATH_BYTES + 64];
        char log[BUSTER_FOREIGN_TEST_PATH_BYTES + 64];
        snprintf(reference, sizeof(reference), "%s/%s", base, linkers[1]);
        snprintf(search, sizeof(search), "-L%s", reference);
        snprintf(program_path, sizeof(program_path), "%s/program", base);
        snprintf(log, sizeof(log), "%s/program-link", base);
        char* executable_inputs[BUSTER_FOREIGN_CORPUS_MAX_SOURCES + 3];
        memcpy(executable_inputs, executable, (uint64_t)executable_count * sizeof(char*));
        executable_inputs[executable_count] = search;
        executable_inputs[executable_count + 1] = (char*)"-lcorpus";
        runnable = foreign_corpus_link(corpus, program, linkers[1], "--lanes=1", FOREIGN_CORPUS_PIE, executable_inputs, executable_count + 2, program_path, log);
        for (uint32_t l = 0; runnable && l <= corpus->linker_count; l += 1)
        {
            char copy[BUSTER_FOREIGN_TEST_PATH_BYTES + 96];
            snprintf(copy, sizeof(copy), "%s/%s/program", base, linkers[l]);
            runnable = !linked[l] || link(program_path, copy) == 0;
        }
        foreign_test_expect(&corpus->tally, runnable, "link the shared kind's program against the reference library", what);
    }
    else if (shared)
    {
        runnable = false;
    }
    // The runs, each by every linker's output.
    for (uint32_t r = 0; runnable && r < BUSTER_ARRAY_LENGTH(program->runs) && (r == 0 || program->runs[r].arguments[0] != 0 || program->runs[r].input != 0); r += 1)
    {
        char stem[32];
        snprintf(stem, sizeof(stem), "run%u", r);
        char place[BUSTER_FOREIGN_TEST_PATH_BYTES + 64];
        snprintf(place, sizeof(place), "%s/buster", base);
        const int status = foreign_corpus_execute(place, &program->runs[r], stem, shared);
        char path[BUSTER_FOREIGN_TEST_PATH_BYTES + 96];
        snprintf(path, sizeof(path), "%s/%s.out", place, stem);
        const String8 output = foreign_test_read(arena, path);
        snprintf(path, sizeof(path), "%s/%s.err", place, stem);
        const String8 errors = foreign_test_read(arena, path);
        if (incremental)
        {
            snprintf(place, sizeof(place), "%s/buster-incremental", base);
            const int incremental_status = foreign_corpus_execute(place, &program->runs[r], stem, false);
            snprintf(path, sizeof(path), "%s/%s.out", place, stem);
            const String8 incremental_output = foreign_test_read(arena, path);
            snprintf(path, sizeof(path), "%s/%s.err", place, stem);
            const String8 incremental_errors = foreign_test_read(arena, path);
            const bool same = status >= 0 && status == incremental_status && output.length == incremental_output.length && errors.length == incremental_errors.length &&
                              memcmp(output.pointer, incremental_output.pointer, output.length) == 0 &&
                              memcmp(errors.pointer, incremental_errors.pointer, errors.length) == 0;
            char run_what[512];
            snprintf(run_what, sizeof(run_what), "%s, run %u: status %d against --incremental's %d", what, r, status, incremental_status);
            foreign_test_expect(&corpus->tally, same, "the --incremental program runs as link-foreign's does", run_what);
        }
        for (uint32_t l = 1; l <= corpus->linker_count; l += 1)
        {
            if (linked[l])
            {
                snprintf(place, sizeof(place), "%s/%s", base, linkers[l]);
                const int their_status = foreign_corpus_execute(place, &program->runs[r], stem, shared);
                snprintf(path, sizeof(path), "%s/%s.out", place, stem);
                const String8 their_output = foreign_test_read(arena, path);
                snprintf(path, sizeof(path), "%s/%s.err", place, stem);
                const String8 their_errors = foreign_test_read(arena, path);
                const bool same = status >= 0 && status == their_status && output.length == their_output.length && errors.length == their_errors.length &&
                                  memcmp(output.pointer, their_output.pointer, output.length) == 0 && memcmp(errors.pointer, their_errors.pointer, errors.length) == 0;
                char run_what[512];
                snprintf(run_what, sizeof(run_what), "%s, run %u: status %d against %s's %d", what, r, status, linkers[l], their_status);
                foreign_test_expect(&corpus->tally, same, "the program runs as the reference linker's does", run_what);
            }
        }
    }
    // The files.
    const DynamicTestImage ours = foreign_corpus_image(files[0]);
    if (linked[0] && shared && program->version_script != 0)
    {
        foreign_corpus_planted(corpus, files[0], what);
    }
    for (uint32_t l = 1; l <= corpus->linker_count; l += 1)
    {
        if (linked[0] && linked[l])
        {
            foreign_corpus_compare(corpus, &ours, &loaded[0], files[l], &loaded[l], linkers[l], what);
        }
    }
    for (uint32_t l = 0; l <= corpus->linker_count; l += 1)
    {
        const DynamicTestImage image = foreign_corpus_image(files[l]);
        if (linked[l] && image.valid)
        {
            // mold's --trace names members that it didn't load too: its output is checked against link-foreign's files, as its
            // names have to confirm (tests/linker/corpus_names.c).
            const ForeignCorpusLoaded* inputs_loaded = strstr(linkers[l], "mold") != 0 ? &loaded[0] : &loaded[l];
            const ForeignCorpusCoverage coverage = foreign_corpus_expect_contents(corpus, &image, inputs_loaded, linkers[l], what);
            if (l == 0)
            {
                const bool debug = program->flags[0] != 0 && strncmp(program->flags[0], "-gdwarf", 7) == 0;
                const bool packed = debug && program->flags[1] != 0 && strncmp(program->flags[1], "-gz=", 4) == 0;
                const uint32_t debug_kinds = 1u << FOREIGN_CORPUS_FIELD_DEBUG_ADDRESS | 1u << FOREIGN_CORPUS_FIELD_DEBUG_PLACE | 1u << FOREIGN_CORPUS_FIELD_DEBUG_STRING;
                foreign_corpus_planted_contents(corpus, files[0], inputs_loaded, &coverage, 1u << FOREIGN_CORPUS_FIELD_DIRECT | (debug ? debug_kinds : 0), packed ? debug_kinds : 0, what);
                foreign_corpus_planted_names(corpus, files[0], inputs_loaded, what);
                if (debug && kind == FOREIGN_CORPUS_PIE)
                {
                    foreign_corpus_planted_debug(corpus, files[0], inputs_loaded, what);
                    foreign_corpus_planted_sets(corpus, files[0], inputs_loaded, what);
                }
                if (packed)
                {
                    foreign_corpus_planted_packed(corpus, files[0], inputs_loaded, base, what);
                }
                if (runnable && kind == FOREIGN_CORPUS_PIE)
                {
                    foreign_corpus_planted_skips(corpus, program, base, files[0], &coverage, what);
                }
            }
        }
    }
    for (uint32_t l = 0; l <= corpus->linker_count; l += 1)
    {
        foreign_corpus_unmap(files[l]);
    }
}

// One program, built by one compiler and linked as each kind of output by every linker, compared.
static void foreign_corpus_program(ForeignCorpus* corpus, const ForeignCorpusProgram* program, const char* compiler)
{
    Arena* arena = corpus->arena;
    const uint64_t saved = arena->length;
    char directory[BUSTER_FOREIGN_TEST_PATH_BYTES];
    char detail[256];
    snprintf(directory, sizeof(directory), "%s/%s-%s", corpus->directory, program->name, compiler);
    snprintf(detail, sizeof(detail), "%s by %s", program->name, compiler);
    char* inputs[BUSTER_FOREIGN_CORPUS_MAX_SOURCES + 1];
    const bool made = mkdir(directory, 0755) == 0;
    const uint32_t input_count = made ? foreign_corpus_build(corpus, program, compiler, directory, inputs) : 0;
    foreign_test_expect(&corpus->tally, input_count != 0, "compile the corpus program", detail);
    char* library[BUSTER_FOREIGN_CORPUS_MAX_SOURCES];
    char* executable[2 * BUSTER_FOREIGN_CORPUS_MAX_SOURCES];
    uint32_t library_count = 0;
    uint32_t executable_count = 0;
    const bool library_part = program->library[0] != 0 && (program->skipped & (1u << FOREIGN_CORPUS_SHARED)) == 0;
    const bool library_built = input_count != 0 && library_part &&
                               foreign_corpus_build_library(corpus, program, compiler, directory, library, &library_count, executable, &executable_count);
    if (library_part)
    {
        foreign_test_expect(&corpus->tally, library_built, "compile the corpus program's library part with -fPIC", detail);
    }
    for (uint32_t kind = 0; input_count != 0 && kind < FOREIGN_CORPUS_KINDS; kind += 1)
    {
        const bool wanted = (program->skipped & (1u << kind)) == 0 && (kind != FOREIGN_CORPUS_SHARED || library_built);
        if (wanted)
        {
            const uint64_t mark = arena->length;
            foreign_corpus_kind(corpus, program, directory, detail, (ForeignCorpusKind)kind, inputs, input_count, library, library_count, executable, executable_count);
            arena_pop_to(arena, mark);
        }
    }
    arena_pop_to(arena, saved);
}

// Whether a directory is on a file system in memory.
static bool foreign_corpus_in_memory(const char* directory)
{
    struct statfs status;
    return statfs(directory, &status) == 0 && (status.f_type == TMPFS_MAGIC || status.f_type == RAMFS_MAGIC);
}

// Starts `arguments` in `folder` and waits for it: whether it ended with status 0. Its standard output and errors go to
// `log`.out and `log`.err.
static bool foreign_corpus_link_in(const char* folder, char** arguments, const char* log)
{
    char output[BUSTER_FOREIGN_TEST_PATH_BYTES + 16];
    char errors[BUSTER_FOREIGN_TEST_PATH_BYTES + 16];
    snprintf(output, sizeof(output), "%s.out", log);
    snprintf(errors, sizeof(errors), "%s.err", log);
    posix_spawn_file_actions_t actions;
    pid_t child = 0;
    int status = -1;
    if (posix_spawn_file_actions_init(&actions) == 0)
    {
        const bool spawned = posix_spawn_file_actions_addopen(&actions, 1, output, O_WRONLY | O_CREAT | O_TRUNC, 0644) == 0 &&
                             posix_spawn_file_actions_addopen(&actions, 2, errors, O_WRONLY | O_CREAT | O_TRUNC, 0644) == 0 &&
                             posix_spawn_file_actions_addchdir_np(&actions, folder) == 0 &&
                             posix_spawnp(&child, arguments[0], &actions, 0, arguments, environ) == 0;
        posix_spawn_file_actions_destroy(&actions);
        status = spawned && waitpid(child, &status, 0) == child ? status : -1;
    }
    return status != -1 && WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

// Prints the first lines of what a linker that failed said.
static void foreign_corpus_print_errors(const char* log, Arena* arena)
{
    const uint64_t mark = arena->length;
    char path[BUSTER_FOREIGN_TEST_PATH_BYTES + 16];
    snprintf(path, sizeof(path), "%s.err", log);
    const String8 text = foreign_test_read(arena, path);
    printf("    %.*s\n", (int)(text.length < 600 ? text.length : 600), text.pointer != 0 ? text.pointer : "");
    arena_pop_to(arena, mark);
}

// Writes `folder`'s response file without its -s and --strip-all to `path`: whether it had one. A stripped output has no
// symbols to compare.
static bool foreign_corpus_unstripped(const char* folder, const char* path, Arena* arena)
{
    const uint64_t mark = arena->length;
    char response[PATH_MAX + 8];
    snprintf(response, sizeof(response), "%s/rsp", folder);
    const String8 text = foreign_test_read(arena, response);
    char* kept = arena_push(arena, text.length + 1, 1);
    uint64_t length = 0;
    bool result = false;
    for (uint64_t at = 0; kept != 0 && at < text.length;)
    {
        const char* end = memchr(text.pointer + at, '\n', text.length - at);
        const uint64_t line = end != 0 ? (uint64_t)(end - (text.pointer + at)) : text.length - at;
        const bool strips = (line == 2 && memcmp(text.pointer + at, "-s", 2) == 0) || (line == 11 && memcmp(text.pointer + at, "--strip-all", 11) == 0);
        result = result || strips;
        if (!strips)
        {
            const uint64_t taken = line + (end != 0 ? 1 : 0);
            memcpy(kept + length, text.pointer + at, taken);
            length += taken;
        }
        at += line + 1;
    }
    result = result && foreign_test_write(path, kept, length);
    arena_pop_to(arena, mark);
    return result;
}

// What the comparison needs of a link's line, `response` or, if that is null, `folder`'s response file, into `loaded`: the names that it wraps, --wrap=NAME or --wrap and
// NAME on the next line, and whether it collects garbage.
static void foreign_corpus_line(const char* folder, const char* response, ForeignCorpusLoaded* loaded, Arena* arena)
{
    char own[PATH_MAX + 8];
    snprintf(own, sizeof(own), "%s/rsp", folder);
    const String8 text = foreign_test_read(arena, response != 0 ? response : own);
    uint32_t capacity = 0;
    for (uint64_t at = 0; at < text.length; at += 1)
    {
        capacity += text.pointer[at] == '\n' ? 1 : 0;
    }
    loaded->wraps = BUSTER_ARENA_PUSH_ARRAY(arena, char*, (uint64_t)capacity + 1);
    loaded->wrap_count = 0;
    loaded->collects = false;
    bool next = false;
    for (char* line = loaded->wraps != 0 ? text.pointer : 0; line != 0 && line < text.pointer + text.length;)
    {
        char* end = memchr(line, '\n', (size_t)(text.pointer + text.length - line));
        char* after = end != 0 ? end + 1 : text.pointer + text.length;
        if (end != 0)
        {
            end[0] = 0;
        }
        char* name = next ? line : strncmp(line, "--wrap=", 7) == 0 ? line + 7 : 0;
        if (name != 0)
        {
            loaded->wraps[loaded->wrap_count] = name;
            loaded->wrap_count += 1;
        }
        next = !next && strcmp(line, "--wrap") == 0;
        loaded->collects = strcmp(line, "--gc-sections") == 0 || (loaded->collects && strcmp(line, "--no-gc-sections") != 0);
        loaded->drops_debug = loaded->drops_debug || strcmp(line, "-S") == 0 || strcmp(line, "--strip-debug") == 0;
        loaded->indexes_debug = loaded->indexes_debug || strcmp(line, "--gdb-index") == 0;
        line = after;
    }
}

// A part of a file, [begin, end), in which a stripped output and its twin may differ.
typedef struct ForeignCorpusExempt ForeignCorpusExempt;
struct ForeignCorpusExempt
{
    uint64_t begin;
    uint64_t end;
};

// Where an output has its build ID's bytes, in the first PT_NOTE with one; empty without.
static ForeignCorpusExempt foreign_corpus_build_id(const DynamicTestImage* image)
{
    ForeignCorpusExempt result = { 0 };
    for (uint32_t i = 0; i < image->header->e_phnum && result.end == 0; i += 1)
    {
        const Elf64_Phdr* segment = &image->program_headers[i];
        const uint64_t align = segment->p_align == 8 ? 8 : 4;
        const bool notes = segment->p_type == PT_NOTE && segment->p_offset <= image->file.length && segment->p_filesz <= image->file.length - segment->p_offset;
        for (uint64_t at = 0; notes && result.end == 0 && at + sizeof(Elf64_Nhdr) <= segment->p_filesz;)
        {
            Elf64_Nhdr note;
            const char* bytes = image->file.pointer + segment->p_offset + at;
            memcpy(&note, bytes, sizeof(note));
            const uint64_t name = sizeof(note);
            const uint64_t description = (name + note.n_namesz + align - 1) & ~(align - 1);
            const uint64_t next = (description + note.n_descsz + align - 1) & ~(align - 1);
            if (note.n_type == NT_GNU_BUILD_ID && note.n_namesz == 4 && at + description + note.n_descsz <= segment->p_filesz && memcmp(bytes + name, "GNU", 4) == 0)
            {
                result = (ForeignCorpusExempt){ .begin = segment->p_offset + at + description, .end = segment->p_offset + at + description + note.n_descsz };
            }
            at += next;
        }
    }
    return result;
}

// Where an output has its section table: nothing reads it at run time, but wild puts it into the first segment.
static ForeignCorpusExempt foreign_corpus_section_table(const DynamicTestImage* image)
{
    return (ForeignCorpusExempt){ .begin = image->header->e_shoff, .end = image->header->e_shoff + (uint64_t)image->header->e_shnum * image->header->e_shentsize };
}

// Whether two outputs are the same program, one with -s and one without: every program header is, and every byte of every
// segment, but for the section table, with its offset, count and names' index in the ELF header, and the build ID, which is a
// hash of the file. `difference` gets what isn't.
static bool foreign_corpus_same_image(const DynamicTestImage* a, const DynamicTestImage* b, char* difference, size_t room)
{
    const ForeignCorpusExempt id = a->valid ? foreign_corpus_build_id(a) : (ForeignCorpusExempt){ 0 };
    const ForeignCorpusExempt other_id = b->valid ? foreign_corpus_build_id(b) : (ForeignCorpusExempt){ 0 };
    const ForeignCorpusExempt table = a->valid ? foreign_corpus_section_table(a) : (ForeignCorpusExempt){ 0 };
    const ForeignCorpusExempt other_table = b->valid ? foreign_corpus_section_table(b) : (ForeignCorpusExempt){ 0 };
    const ForeignCorpusExempt exempt[] = {
        { offsetof(Elf64_Ehdr, e_shoff), offsetof(Elf64_Ehdr, e_shoff) + sizeof(Elf64_Off) },
        { offsetof(Elf64_Ehdr, e_shnum), sizeof(Elf64_Ehdr) },
        id,
        table,
        other_table,
    };
    _Static_assert(offsetof(Elf64_Ehdr, e_shstrndx) + sizeof(Elf64_Half) == sizeof(Elf64_Ehdr) && offsetof(Elf64_Ehdr, e_shnum) + sizeof(Elf64_Half) == offsetof(Elf64_Ehdr, e_shstrndx), "the two last fields");
    bool result = a->valid && b->valid && id.begin == other_id.begin && id.end == other_id.end;
    snprintf(difference, room, "%s", result ? "" : "no image, or build IDs at two places");
    if (result && (a->header->e_phnum != b->header->e_phnum || memcmp(a->program_headers, b->program_headers, a->header->e_phnum * sizeof(Elf64_Phdr)) != 0))
    {
        result = false;
        snprintf(difference, room, "the program headers");
    }
    for (uint32_t i = 0; result && i < a->header->e_phnum; i += 1)
    {
        const Elf64_Phdr* segment = &a->program_headers[i];
        const uint64_t end = segment->p_offset + segment->p_filesz;
        result = segment->p_filesz == 0 || (end >= segment->p_offset && end <= a->file.length && end <= b->file.length);
        // From one exempt part to the next.
        for (uint64_t at = segment->p_offset; result && at < end;)
        {
            uint64_t stop = end;
            uint64_t skip = end;
            for (uint32_t e = 0; e < BUSTER_ARRAY_LENGTH(exempt); e += 1)
            {
                const bool ahead = exempt[e].end > at && exempt[e].begin < stop && exempt[e].begin != exempt[e].end;
                skip = ahead ? exempt[e].end : skip;
                stop = ahead ? (exempt[e].begin > at ? exempt[e].begin : at) : stop;
            }
            result = memcmp(a->file.pointer + at, b->file.pointer + at, stop - at) == 0;
            if (!result)
            {
                snprintf(difference, room, "a byte in segment %u, from %#" PRIx64 " to %#" PRIx64 " of the file", i, at, stop);
            }
            at = skip > stop ? skip : end;
        }
    }
    return result;
}

// What foreign_corpus_same_image has to see, planted one at a time into a copy of an output: a byte of a segment, another
// permission, another address, and a build ID or a section table of another kind, which it has to let pass.
static void foreign_corpus_planted_image(ForeignCorpus* corpus, String8 file, const char* detail)
{
    static const char* const names[] = { "nothing", "a byte of the last segment", "a permission", "an address", "a build ID", "a section table" };
    Arena* arena = corpus->arena;
    const DynamicTestImage image = foreign_corpus_image(file);
    for (uint32_t fault = 0; image.valid && fault < BUSTER_ARRAY_LENGTH(names); fault += 1)
    {
        const uint64_t mark = arena->length;
        char* copy = arena_push(arena, file.length, 64);
        bool planted = copy != 0;
        if (planted)
        {
            memcpy(copy, file.pointer, file.length);
            Elf64_Ehdr* header = (Elf64_Ehdr*)copy;
            Elf64_Phdr* segments = (Elf64_Phdr*)(copy + header->e_phoff);
            const ForeignCorpusExempt id = foreign_corpus_build_id(&image);
            uint32_t last = 0;
            for (uint32_t i = 0; i < header->e_phnum; i += 1)
            {
                last = segments[i].p_type == PT_LOAD && segments[i].p_filesz != 0 ? i : last;
            }
            switch (fault)
            {
                case 1: copy[segments[last].p_offset + segments[last].p_filesz - 1] ^= 1; break;
                case 2: segments[last].p_flags ^= PF_X; break;
                case 3: segments[last].p_vaddr += 0x1000; break;
                case 4:
                    planted = id.end != 0;
                    copy[planted ? id.begin : 0] ^= planted ? 1 : 0;
                    break;
                case 5:
                    header->e_shoff += 8;
                    header->e_shnum += 1;
                    header->e_shstrndx += 1;
                    break;
                default: break;
            }
        }
        // The section table of the copy isn't what is read here, so the image is made by hand.
        DynamicTestImage changed = image;
        changed.file.pointer = copy;
        changed.header = (const Elf64_Ehdr*)copy;
        changed.program_headers = copy != 0 ? (const Elf64_Phdr*)(copy + image.header->e_phoff) : 0;
        char difference[128];
        const bool same = planted && foreign_corpus_same_image(&image, &changed, difference, sizeof(difference));
        const bool harmless = fault == 0 || fault >= 4;
        char what[BUSTER_FOREIGN_TEST_PATH_BYTES + 64];
        snprintf(what, sizeof(what), "%s, planted: %s", detail, names[fault]);
        // The corpus's own links have a build ID only where the response file asks for one.
        foreign_test_expect(&corpus->tally, same == harmless || (fault == 4 && !planted && copy != 0), "two outputs that differ only by -s are told from others", what);
        arena_pop_to(arena, mark);
    }
}

// The command of link-foreign for a response file: `linker` with "@FILE", or, where the build has no buster-ld (Develop and
// the sanitizers' have none), this executable's link-foreign with the file's lines, one word each. Then the options that
// each of the suite's links gets.
static char** foreign_corpus_suite_command(const char* linker, const char* folder, char* response, char* output, char* lanes, Arena* arena)
{
    const bool published = access(linker, X_OK) == 0;
    char path[2 * PATH_MAX];
    snprintf(path, sizeof(path), "%s%s%s", response[1] == '/' ? "" : folder, response[1] == '/' ? "" : "/", response + 1);
    const String8 text = published ? (String8){ 0 } : foreign_test_read(arena, path);
    uint64_t capacity = 9;
    for (uint64_t at = 0; at < text.length; at += 1)
    {
        capacity += text.pointer[at] == '\n' ? 1 : 0;
    }
    char** result = BUSTER_ARENA_PUSH_ARRAY(arena, char*, capacity);
    uint64_t count = 0;
    if (result != 0)
    {
        result[count++] = published ? (char*)linker : (char*)"/proc/self/exe";
        result[count++] = published ? response : (char*)"link-foreign";
        for (char* line = text.pointer; line != 0 && line < text.pointer + text.length && count + 6 < capacity;)
        {
            char* end = memchr(line, '\n', (size_t)(text.pointer + text.length - line));
            result[count++] = line;
            line = end != 0 ? end + 1 : text.pointer + text.length;
            line[-1] = end != 0 ? 0 : line[-1];
        }
        result[count++] = (char*)"--trace";
        result[count++] = (char*)"-o";
        result[count++] = output;
        result[count++] = lanes;
        result[count] = 0;
    }
    return result;
}

// One link of a suite: `folder` with its response file, by link-foreign on 1, 3 and all lanes and by each reference
// linker, into `base`. One that strips its output is linked once more without that, and those outputs are compared.
static void foreign_corpus_suite_link(ForeignCorpus* corpus, const char* folder, const char* name, const char* base, bool keep)
{
    static const char* const lanes[] = { "--lanes=1", "--lanes=3", 0, "--lanes=1" };
    Arena* arena = corpus->arena;
    const uint64_t mark = arena->length;
    char unstripped[BUSTER_FOREIGN_TEST_PATH_BYTES + 64];
    char response[BUSTER_FOREIGN_TEST_PATH_BYTES + 72];
    snprintf(unstripped, sizeof(unstripped), "%s/%s.rsp", base, name);
    const bool stripped = foreign_corpus_unstripped(folder, unstripped, arena);
    snprintf(response, sizeof(response), "@%s", stripped ? unstripped : "rsp");
    // buster-ld beside this executable.
    char linker[PATH_MAX + 16];
    const ssize_t length = readlink("/proc/self/exe", linker, PATH_MAX);
    linker[length > 0 ? length : 0] = 0;
    char* slash = strrchr(linker, '/');
    snprintf(slash != 0 ? slash + 1 : linker, 16, "buster-ld");
    char ours_path[BUSTER_FOREIGN_TEST_PATH_BYTES + 64];
    // The later outputs, in a folder of their own: an output that defines versions has its file's name in it.
    char again[BUSTER_FOREIGN_TEST_PATH_BYTES + 8];
    char log[BUSTER_FOREIGN_TEST_PATH_BYTES + 96];
    String8 ours = { 0 };
    ForeignCorpusLoaded our_files = { 0 };
    snprintf(ours_path, sizeof(ours_path), "%s/%s.buster", base, name);
    snprintf(again, sizeof(again), "%s/again", base);
    mkdir(again, 0755);
    for (uint32_t l = 0; l < (stripped ? 4u : 3u) && (l == 0 || ours.length != 0); l += 1)
    {
        const bool whole = l == 3;
        char output[BUSTER_FOREIGN_TEST_PATH_BYTES + 80];
        snprintf(output, sizeof(output), "%s/%s.buster", l == 0 ? base : again, name);
        snprintf(log, sizeof(log), "%s.link", output);
        char** arguments = foreign_corpus_suite_command(linker, folder, whole ? response : (char*)"@rsp", output, (char*)lanes[l], arena);
        const bool linked = arguments != 0 && foreign_corpus_link_in(folder, arguments, log);
        char what[BUSTER_FOREIGN_TEST_PATH_BYTES + 64];
        snprintf(what, sizeof(what), "%s, linked by buster, %s", name, whole ? "without -s" : lanes[l] != 0 ? lanes[l] : "on all lanes");
        foreign_test_expect(&corpus->tally, linked, "link the suite's program", what);
        const String8 file = linked ? foreign_corpus_map(output) : (String8){ 0 };
        if (!linked)
        {
            foreign_corpus_print_errors(log, arena);
        }
        else if (l == 0 || whole)
        {
            const DynamicTestImage before = foreign_corpus_image(ours);
            const DynamicTestImage after = foreign_corpus_image(file);
            char difference[128] = "";
            const bool same = !whole || foreign_corpus_same_image(&before, &after, difference, sizeof(difference));
            snprintf(what + strlen(what), sizeof(what) - strlen(what), "%s%s", same ? "" : ": ", difference);
            foreign_test_expect(&corpus->tally, same, "-s changes nothing that is loaded", what);
            if (whole && corpus->system.found)
            {
                foreign_corpus_planted_image(corpus, file, what);
            }
            foreign_corpus_unmap(ours);
            char trace[BUSTER_FOREIGN_TEST_PATH_BYTES + 112];
            snprintf(trace, sizeof(trace), "%s.out", log);
            ours = file;
            our_files = foreign_corpus_loaded(trace, folder, arena);
            foreign_corpus_line(folder, 0, &our_files, arena);
        }
        else
        {
            const bool same = file.length == ours.length && memcmp(file.pointer, ours.pointer, file.length) == 0;
            foreign_test_expect(&corpus->tally, same, "link-foreign writes the same bytes as on one lane", what);
            foreign_corpus_unmap(file);
            unlink(output);
        }
    }
    const DynamicTestImage image = foreign_corpus_image(ours);
    if (image.valid)
    {
        foreign_corpus_expect_contents(corpus, &image, &our_files, "buster", name);
    }
    for (uint32_t l = 0; image.valid && l < corpus->linker_count; l += 1)
    {
        char output[BUSTER_FOREIGN_TEST_PATH_BYTES + 80];
        snprintf(output, sizeof(output), "%s/%s.%s", base, name, corpus->linkers[l]);
        snprintf(log, sizeof(log), "%s.link", output);
        // Only lld's --trace is evidence of what it loaded, and wild takes the option for one with a value.
        const bool lld = strstr(corpus->linkers[l], "lld") != 0;
        // lld's, and those of the linkers made from it, auld and bald.
        const bool redirects = lld || strcmp(corpus->linkers[l], "auld") == 0 || strcmp(corpus->linkers[l], "bald") == 0;
        char* arguments[] = {
            (char*)corpus->linkers[l], response, (char*)"-o", output, lld ? (char*)"--trace" : 0, 0,
        };
        const bool linked = foreign_corpus_link_in(folder, arguments, log);
        // A reference that can't link it is no fault of link-foreign's, but then nothing was compared with it.
        foreign_test_expect(&corpus->tally, linked, "link the suite's program by the reference linker", output);
        if (linked)
        {
            char trace[BUSTER_FOREIGN_TEST_PATH_BYTES + 112];
            snprintf(trace, sizeof(trace), "%s.out", log);
            const String8 file = foreign_corpus_map(output);
            ForeignCorpusLoaded files = lld ? foreign_corpus_loaded(trace, folder, arena) : (ForeignCorpusLoaded){ 0 };
            foreign_corpus_line(folder, 0, &files, arena);
            files.wraps_defined = redirects;
            our_files.wraps_defined = redirects;
            const DynamicTestImage theirs = foreign_corpus_image(file);
            // Each linker's garbage collection keeps what it takes for reachable, and mold's differs from lld's: lld's output
            // is the one that is compared symbol by symbol, and every one's contents are checked.
            if (lld)
            {
                foreign_corpus_compare(corpus, &image, &our_files, file, &files, corpus->linkers[l], name);
            }
            // The others are checked against link-foreign's files.
            if (theirs.valid)
            {
                foreign_corpus_expect_contents(corpus, &theirs, lld ? &files : &our_files, corpus->linkers[l], name);
            }
            foreign_corpus_unmap(file);
        }
        else
        {
            foreign_corpus_print_errors(log, arena);
        }
        if (!keep)
        {
            unlink(output);
        }
    }
    foreign_corpus_unmap(ours);
    if (!keep)
    {
        unlink(ours_path);
        snprintf(log, sizeof(log), "%s/%s.buster", again, name);
        unlink(log);
        rmdir(again);
    }
    arena_pop_to(arena, mark);
}

// Every link of the suite in `suite`, or those of `links`, into `base`, and whether there was one.
static bool foreign_corpus_suite(ForeignCorpus* corpus, const char* suite, char** links, uint32_t link_count, const char* base, bool keep)
{
    uint32_t found = 0;
    struct dirent** entries = 0;
    const int count = scandir(suite, &entries, 0, alphasort);
    for (int i = 0; i < count; i += 1)
    {
        bool wanted = link_count == 0 && entries[i]->d_name[0] != '.';
        for (uint32_t l = 0; l < link_count; l += 1)
        {
            wanted = wanted || strcmp(links[l], entries[i]->d_name) == 0;
        }
        char folder[PATH_MAX];
        char response[PATH_MAX + 8];
        snprintf(folder, sizeof(folder), "%s/%s", suite, entries[i]->d_name);
        snprintf(response, sizeof(response), "%s/rsp", folder);
        if (wanted && access(response, R_OK) == 0)
        {
            found += 1;
            foreign_corpus_suite_link(corpus, folder, entries[i]->d_name, base, keep);
        }
        free(entries[i]);
    }
    free(entries);
    const bool all = found != 0 && (link_count == 0 || found == link_count);
    foreign_test_expect(&corpus->tally, all, "find each link's folder with its response file", suite);
    return all;
}

// One output of a suite's link, whichever linker made it (#6364): `trace` names the files that the link loads, as buster-ld
// prints them, and `twin` is the output of the same linker without -s, where the response file has it. `redirects` is for
// the linkers that --wrap an object's references to its own definitions too, as lld does. `line` is a file with the link's whole line, or
// null for the folder's response file, and `opened` names files that it may have loaded beside those of `trace`, or is null.
static void foreign_corpus_check_output(ForeignCorpus* corpus, const char* folder, const char* output, const char* trace, const char* twin, bool redirects, const char* line, const char* opened)
{
    Arena* arena = corpus->arena;
    ForeignCorpusLoaded loaded = foreign_corpus_loaded(trace, folder, arena);
    const ForeignCorpusLoaded wide = opened != 0 ? foreign_corpus_loaded(opened, folder, arena) : (ForeignCorpusLoaded){ 0 };
    loaded.opened = wide.files;
    loaded.opened_count = wide.count;
    foreign_corpus_line(folder, line, &loaded, arena);
    loaded.wraps_defined = redirects;
    const String8 file = foreign_corpus_map(output);
    const String8 whole = twin != 0 ? foreign_corpus_map(twin) : (String8){ 0 };
    const DynamicTestImage image = foreign_corpus_image(file);
    const DynamicTestImage other = foreign_corpus_image(twin != 0 ? whole : file);
    foreign_test_expect(&corpus->tally, image.valid && other.valid && loaded.count != 0, "read the output, its twin and the files that it was made of", output);
    if (image.valid && other.valid)
    {
        char difference[128] = "";
        char what[BUSTER_FOREIGN_TEST_PATH_BYTES + 160];
        const bool same = twin == 0 || foreign_corpus_same_image(&image, &other, difference, sizeof(difference));
        snprintf(what, sizeof(what), "%.*s: %s", BUSTER_FOREIGN_TEST_PATH_BYTES, output, difference);
        foreign_test_expect(&corpus->tally, same, "-s changes nothing that is loaded", what);
        foreign_corpus_expect_contents(corpus, &other, &loaded, "the linker", foreign_corpus_base_name(folder));
    }
    foreign_corpus_unmap(file);
    foreign_corpus_unmap(whole);
}

// A suite of one link made from the C program that clang compiled in `directory`: its response file has the objects by
// paths relative to the folder, as mold's suite has them.
static void foreign_corpus_own_suite(ForeignCorpus* corpus)
{
    static const char* const objects[] = { "corpus_main.c.o", "corpus_counter.c.o", "libcorpus.a" };
    const char* system = corpus->system.directories[0];
    char suite[BUSTER_FOREIGN_TEST_PATH_BYTES];
    char folder[BUSTER_FOREIGN_TEST_PATH_BYTES + 16];
    char path[BUSTER_FOREIGN_TEST_PATH_BYTES + 32];
    char target[BUSTER_FOREIGN_TEST_PATH_BYTES + 32];
    char text[8 * BUSTER_FOREIGN_TEST_PATH_BYTES];
    snprintf(suite, sizeof(suite), "%s/suite", corpus->directory);
    snprintf(folder, sizeof(folder), "%s/c-fixture", suite);
    snprintf(path, sizeof(path), "%s/in", folder);
    snprintf(target, sizeof(target), "%s/c-fixture-clang", corpus->directory);
    bool ready = access(target, R_OK) == 0;
    if (ready)
    {
        ready = mkdir(suite, 0755) == 0 && mkdir(folder, 0755) == 0 && symlink(target, path) == 0;
        int used = snprintf(text, sizeof(text), "-pie\n-dynamic-linker\n/lib64/ld-linux-x86-64.so.2\n-s\n-o\nout\n--hash-style=gnu\n--eh-frame-hdr\n--wrap=corpus_in_data\n");
        for (uint32_t i = 0; i < RUNTIME_OBJECTS; i += 1)
        {
            if (i == RUNTIME_OBJECT_END)
            {
                for (uint32_t o = 0; o < BUSTER_ARRAY_LENGTH(objects); o += 1)
                {
                    used += snprintf(text + used, sizeof(text) - (uint64_t)used, "in/%s\n", objects[o]);
                }
                used += snprintf(text + used, sizeof(text) - (uint64_t)used, "%s\n%s\n%s\n-lm\n-lc\n-lgcc\n--as-needed\n-lgcc_s\n--no-as-needed\n", system,
                                 corpus->system.directories[1], corpus->system.directories[2]);
            }
            used += corpus->objects[FOREIGN_CORPUS_PIE][i][0] != 0 ? snprintf(text + used, sizeof(text) - (uint64_t)used, "%s\n", corpus->objects[FOREIGN_CORPUS_PIE][i]) : 0;
        }
        snprintf(path, sizeof(path), "%s/rsp", folder);
        ready = ready && foreign_test_write(path, text, (uint64_t)used);
        foreign_test_expect(&corpus->tally, ready, "write a suite of one link", folder);
        if (ready)
        {
            foreign_corpus_suite(corpus, suite, 0, 0, corpus->directory, true);
        }
    }
}

static int run_foreign_corpus_tests(int argc, char** argv)
{
    ForeignCorpus* corpus = calloc(1, sizeof(ForeignCorpus));
    const char* base = oracle_temporary_directory();
    const char* sqlite = 0;
    const char* lua = 0;
    const char* llvm = 0;
    bool keep = false;
    bool valid = corpus != 0;
    const char* compilers = "gcc,clang";
    const char* linkers = "ld.lld,mold";
    const char* suite = 0;
    char* const* checked = 0;
    const char* twin = 0;
    bool redirects = false;
    const char* line = 0;
    const char* opened = 0;
    char* links[64];
    uint32_t link_count = 0;
    for (int i = 0; valid && i < argc; i += 1)
    {
        const bool has_value = i + 1 < argc;
        if (strcmp(argv[i], "--directory") == 0 && has_value)
        {
            base = argv[++i];
        }
        else if (strcmp(argv[i], "--sqlite") == 0 && has_value)
        {
            sqlite = argv[++i];
        }
        else if (strcmp(argv[i], "--lua") == 0 && has_value)
        {
            lua = argv[++i];
        }
        else if (strcmp(argv[i], "--llvm") == 0 && has_value)
        {
            llvm = argv[++i];
        }
        else if (strcmp(argv[i], "--self") == 0 && has_value)
        {
            corpus->self = argv[++i];
        }
        else if (strcmp(argv[i], "--compilers") == 0 && has_value)
        {
            compilers = argv[++i];
        }
        else if (strcmp(argv[i], "--linkers") == 0 && has_value)
        {
            linkers = argv[++i];
        }
        else if (strcmp(argv[i], "--keep") == 0)
        {
            keep = true;
        }
        else if (strcmp(argv[i], "--suite") == 0 && has_value)
        {
            suite = argv[++i];
        }
        else if (strcmp(argv[i], "--output") == 0 && i + 3 < argc)
        {
            checked = argv + i + 1;
            i += 3;
        }
        else if (strcmp(argv[i], "--twin") == 0 && has_value)
        {
            twin = argv[++i];
        }
        else if (strcmp(argv[i], "--line") == 0 && has_value)
        {
            line = argv[++i];
        }
        else if (strcmp(argv[i], "--opened") == 0 && has_value)
        {
            opened = argv[++i];
        }
        else if (strcmp(argv[i], "--redirects") == 0)
        {
            redirects = true;
        }
        else if (suite != 0 && argv[i][0] != '-' && link_count < BUSTER_ARRAY_LENGTH(links))
        {
            links[link_count] = argv[i];
            link_count += 1;
        }
        else
        {
            valid = false;
        }
    }
    // The lists, split at commas in place of copies of them.
    char compiler_list[256];
    char linker_list[256];
    if (valid)
    {
        snprintf(compiler_list, sizeof(compiler_list), "%s", compilers);
        snprintf(linker_list, sizeof(linker_list), "%s", linkers);
        for (char* item = strtok(compiler_list, ","); item != 0 && corpus->compiler_count < BUSTER_ARRAY_LENGTH(corpus->compilers); item = strtok(0, ","))
        {
            corpus->compilers[corpus->compiler_count++] = item;
        }
        for (char* item = strtok(linker_list, ","); item != 0 && corpus->linker_count < BUSTER_ARRAY_LENGTH(corpus->linkers); item = strtok(0, ","))
        {
            corpus->linkers[corpus->linker_count++] = item;
        }
        valid = corpus->compiler_count != 0 && corpus->linker_count != 0;
    }
    // Room for the rows of a program of tens of millions of symbols.
    Arena arena = arena_reserve(1ull << 37);
    bool passed = valid;
    if (!valid)
    {
        printf("usage: test-foreign-corpus [--sqlite DIR] [--lua DIR] [--self DIR] [--llvm DIR] [--compilers LIST] [--linkers LIST] [--directory PATH] [--keep] [--suite DIR [LINK...]]\n"
               "       test-foreign-corpus --output FOLDER FILE TRACE [--twin FILE] [--redirects] [--line FILE] [--opened TRACE]\n");
    }
    else if (checked != 0)
    {
        corpus->arena = &arena;
        corpus->tally = (ForeignTestTally){ .check = "foreign corpus" };
        foreign_corpus_check_output(corpus, checked[0], checked[1], checked[2], twin, redirects, line, opened);
        passed = foreign_test_report(&corpus->tally);
    }
    else if (suite != 0 && foreign_corpus_in_memory(base))
    {
        // The outputs would take the memory that the links need.
        printf("test-foreign-corpus: --suite needs a --directory on a disk: %s is in memory\n", base);
        passed = false;
    }
    else
    {
        snprintf(corpus->directory, sizeof(corpus->directory), "%s/buster-corpus-XXXXXX", base);
        const bool made = mkdtemp(corpus->directory) != 0;
        passed = arena.base != 0 && made;
        if (!made)
        {
            printf("test-foreign-corpus: can't make a folder in %s: %s\n", base, strerror(errno));
            corpus->directory[0] = 0;
        }
        // The linkers of a suite start in other folders.
        char absolute[PATH_MAX];
        if (passed && realpath(corpus->directory, absolute) != 0)
        {
            passed = (uint64_t)snprintf(corpus->directory, sizeof(corpus->directory), "%s", absolute) < sizeof(corpus->directory);
        }
        corpus->arena = &arena;
        corpus->tally = (ForeignTestTally){ .check = "foreign corpus" };
        const long online = sysconf(_SC_NPROCESSORS_ONLN);
        corpus->jobs = online > 0 ? (uint32_t)online : 1;
        foreign_test_system(&corpus->system);
        passed = passed && (corpus->system.found || suite != 0);
        foreign_corpus_objects(corpus);
        for (uint32_t f = 0; passed && suite == 0 && f < BUSTER_ARRAY_LENGTH(foreign_corpus_fixtures); f += 1)
        {
            char path[BUSTER_FOREIGN_TEST_PATH_BYTES + 64];
            snprintf(path, sizeof(path), "%s/%s", corpus->directory, foreign_corpus_fixtures[f].file);
            passed = foreign_test_write(path, foreign_corpus_fixtures[f].text, strlen(foreign_corpus_fixtures[f].text));
        }
    }
    if (checked != 0)
    {
        // It needs none of the corpus.
    }
    else if (passed && suite != 0)
    {
        foreign_corpus_suite(corpus, suite, links, link_count, corpus->directory, keep);
        passed = foreign_test_report(&corpus->tally);
    }
    else if (passed)
    {
        ForeignCorpusProgram* programs = calloc(14, sizeof(ForeignCorpusProgram));
        uint32_t count = 0;
        programs[count++] = (ForeignCorpusProgram){
            .name = "c-fixture",
            .sources = { "corpus_main.c", "corpus_counter.c", "corpus_table.S", "corpus_quiet.c" },
            .archived = { "corpus_names.c", "corpus_scale.c", "corpus_unused.c" },
            .flags = { "-gdwarf-4" },
            .libraries = { "-lm" },
            .runs = {
                { .input = "a line of input\n" },
                { .arguments = { "first", "second" } },
            },
            .library = { "corpus_counter.c", "corpus_names.c", "corpus_scale.c", "corpus_unused.c" },
            .version_script = "corpus.versions",
        };
        programs[count++] = (ForeignCorpusProgram){
            .name = "cxx-fixture",
            .cxx = true,
            .sources = { "corpus_shapes.cpp", "corpus_throw.cpp", "corpus_table.S" },
            .flags = { "-gdwarf-5" },
            .runs = {
                { .arguments = { 0 } },
                { .arguments = { "x", "y" } },
            },
            .library = { "corpus_throw.cpp" },
        };
        // The same with compressed debug sections, whatever the host's assembler does without being asked, as one kind of output.
        programs[count] = programs[0];
        programs[count].name = "c-fixture-zlib";
        programs[count].flags[1] = "-gz=zlib";
        programs[count].skipped = ~(1u << FOREIGN_CORPUS_PIE);
        count += 1;
        programs[count] = programs[1];
        programs[count].name = "cxx-fixture-zstd";
        programs[count].flags[1] = "-gz=zstd";
        programs[count].skipped = ~(1u << FOREIGN_CORPUS_PIE);
        count += 1;
        if (sqlite != 0)
        {
            programs[count++] = (ForeignCorpusProgram){
                .name = "sqlite",
                .directory = sqlite,
                .sources = { "shell.c", "sqlite3.c" },
                .libraries = { "-lm" },
                .runs = {
                    { .input = "create table t(a integer primary key, b text, c real);\n"
                               "insert into t(b, c) values ('x', 1.5), ('y', 2.25), ('z', 3.125);\n"
                               "select count(*), sum(c), group_concat(b, '-') from t;\n"
                               "select printf('%08.3f', avg(c)), upper(b) from t where c > 2 order by c desc;\n" },
                    { .input = "with recursive n(x) as (select 1 union all select x + 1 from n where x < 1000)\n"
                               "select sum(x), max(x), json_object('a', 1, 'b', json_array(1, 2.5, 'three')) from n;\n"
                               "select json_extract('{\"k\":[1,{\"v\":42}]}', '$.k[1].v'), hex(zeroblob(3)), length(zeroblob(17));\n" },
                    { .input = ".mode csv\nselect 1, 'two', 3.0;\n.mode box\nselect 'boxed' as column_name;\n" },
                    { .input = "select * from missing_table;\n" },
                    { .arguments = { "-version" } },
                },
                .library = { "sqlite3.c" },
            };
        }
        if (lua != 0)
        {
            ForeignCorpusProgram* program = &programs[count++];
            *program = (ForeignCorpusProgram){
                .name = "lua",
                .directory = lua,
                .sources = { "lua.c" },
                .archived = { "lapi.c", "lcode.c", "lctype.c", "ldebug.c", "ldo.c", "ldump.c", "lfunc.c", "lgc.c", "llex.c", "lmem.c", "lobject.c",
                              "lopcodes.c", "lparser.c", "lstate.c", "lstring.c", "ltable.c", "ltm.c", "lundump.c", "lvm.c", "lzio.c", "lauxlib.c",
                              "lbaselib.c", "lcorolib.c", "ldblib.c", "liolib.c", "lmathlib.c", "loadlib.c", "loslib.c", "lstrlib.c", "ltablib.c",
                              "lutf8lib.c", "linit.c" },
                .flags = { "-DLUA_USE_LINUX" },
                .libraries = { "-lm", "-ldl" },
                .runs = {
                    { .arguments = { "-" }, .input = "local t = {} for i = 1, 100 do t[i] = i * i end\n"
                                                     "print(#t, t[100], string.format('%5.2f %x %s', math.pi, 255, tostring(nil)))\n"
                                                     "local co = coroutine.wrap(function(a) local b = coroutine.yield(a + 1) return b * 2 end)\n"
                                                     "print(co(1), co(21), select('#', 1, 2, 3))\n"
                                                     "print(pcall(error, {code = 7}), string.rep('ab', 3, ','), utf8.char(72, 228))\n"
                                                     "io.stderr:write('stderr line\\n') os.exit(5)\n" },
                    { .arguments = { "-e", "print(string.gsub('hello world', 'o', '0'), math.type(1), math.type(1.0), 7 // 2, 7 % -3)" } },
                },
            };
            memcpy(program->library, program->archived, sizeof(program->library));
        }
        if (corpus->self != 0)
        {
            ForeignCorpusProgram* program = &programs[count++];
            *program = (ForeignCorpusProgram){
                .name = "self",
                .directory = corpus->self,
                .only_compiler = "clang",
                .sources = { "src/buster/app/main.c", "src/buster/app/main_unit_link.c", "src/buster/app/main_unit_executable.c",
                             "src/buster/app/main_unit_dynamic.c", "src/buster/tools/dev/lane_benchmark.c",
                             "src/buster/tools/dev/write_benchmark.c", "src/buster/tools/dev/import_benchmark.c",
                             "src/buster/tools/dev/link_benchmark.c", "src/buster/tools/dev/resolve_benchmark.c", "src/buster/tools/dev/floors_benchmark.c" },
                .libraries = { "-lm", "-ldl" },
                .runs = {
                    { .arguments = { "test-floors-input" } },
                    { .arguments = { "test-link" } },
                },
            };
            char* include = arena_push(&arena, BUSTER_FOREIGN_TEST_PATH_BYTES + 8, 1);
            snprintf(include, BUSTER_FOREIGN_TEST_PATH_BYTES + 8, "-I%s/src", corpus->self);
            const char* flags[] = { "-march=native", include, "-fwrapv", "-funsigned-char", "-fno-strict-aliasing" };
            memcpy(program->flags, flags, sizeof(flags));
        }
        if (llvm != 0)
        {
            char* include = arena_push(&arena, BUSTER_FOREIGN_TEST_PATH_BYTES + 8, 1);
            char* library_directory = arena_push(&arena, BUSTER_FOREIGN_TEST_PATH_BYTES + 8, 1);
            snprintf(include, BUSTER_FOREIGN_TEST_PATH_BYTES + 8, "-I%s/include", llvm);
            snprintf(library_directory, BUSTER_FOREIGN_TEST_PATH_BYTES + 8, "-L%s/lib", llvm);
            const char* flags[] = { include, "-std=c++17", "-D_GNU_SOURCE", "-D__STDC_CONSTANT_MACROS", "-D__STDC_FORMAT_MACROS", "-D__STDC_LIMIT_MACROS" };
            ForeignCorpusProgram* broad = &programs[count++];
            *broad = (ForeignCorpusProgram){
                .name = "llvm",
                .cxx = true,
                .only_compiler = "clang",
                .sources = { "corpus_llvm_main.cpp" },
                .archived = { "corpus_llvm_work.cpp" },
                .libraries = { library_directory, "-lLLVM" },
                .runs = {
                    { .arguments = { 0 } },
                    { .arguments = { "x", "y" } },
                },
                .library = { "corpus_llvm_work.cpp" },
                // No archive of the whole of libLLVM beside the shared one, so the static kinds have nothing to link.
                .skipped = (1u << FOREIGN_CORPUS_STATIC) | (1u << FOREIGN_CORPUS_STATIC_PIE),
            };
            memcpy(broad->flags, flags, sizeof(flags));
            ForeignCorpusProgram* clang = &programs[count++];
            *clang = (ForeignCorpusProgram){
                .name = "llvm-clang",
                .cxx = true,
                .only_compiler = "clang",
                .sources = { "corpus_llvm_clang_main.cpp" },
                .archived = { "corpus_llvm_clang_work.cpp" },
                .libraries = { library_directory, "-lclang" },
                .runs = {
                    { .arguments = { 0 } },
                    { .arguments = { "x", "y" } },
                },
                .library = { "corpus_llvm_clang_work.cpp" },
                .skipped = (1u << FOREIGN_CORPUS_STATIC) | (1u << FOREIGN_CORPUS_STATIC_PIE),
            };
            memcpy(clang->flags, flags, sizeof(flags));
            char* support = arena_push(&arena, BUSTER_FOREIGN_TEST_PATH_BYTES + 8, 1);
            char* demangle = arena_push(&arena, BUSTER_FOREIGN_TEST_PATH_BYTES + 8, 1);
            snprintf(support, BUSTER_FOREIGN_TEST_PATH_BYTES + 8, "%s/lib/libLLVMSupport.a", llvm);
            snprintf(demangle, BUSTER_FOREIGN_TEST_PATH_BYTES + 8, "%s/lib/libLLVMDemangle.a", llvm);
            ForeignCorpusProgram* support_program = &programs[count++];
            *support_program = (ForeignCorpusProgram){
                .name = "llvm-support",
                .cxx = true,
                .only_compiler = "clang",
                .sources = { "corpus_llvm_support_main.cpp" },
                .archived = { "corpus_llvm_support_work.cpp" },
                .libraries = { support, demangle },
                .runs = {
                    { .arguments = { 0 } },
                    { .arguments = { "x", "y" } },
                },
                .library = { "corpus_llvm_support_work.cpp" },
            };
            memcpy(support_program->flags, flags, sizeof(flags));
        }
        for (uint32_t p = 0; p < count; p += 1)
        {
            for (uint32_t c = 0; c < corpus->compiler_count; c += 1)
            {
                if (programs[p].only_compiler == 0 || strcmp(programs[p].only_compiler, corpus->compilers[c]) == 0)
                {
                    foreign_corpus_program(corpus, &programs[p], corpus->compilers[c]);
                }
            }
        }
        foreign_corpus_own_suite(corpus);
        for (uint32_t kind = FOREIGN_CORPUS_FIELDS; kind < FOREIGN_CORPUS_FIELD_OTHER; kind += 1)
        {
            foreign_test_expect(&corpus->tally, corpus->noticed[kind] != 0, "a program of the corpus notices a wrong value in each kind of field that the contents check skips", foreign_corpus_field_names[kind]);
        }
        bool clang = false;
        for (uint32_t c = 0; c < corpus->compiler_count; c += 1)
        {
            clang = clang || strcmp(corpus->compilers[c], "clang") == 0;
        }
        foreign_test_expect(&corpus->tally, !clang || corpus->tables != 0, "a program of the corpus has a line table that stands alone", "clang");
        foreign_test_expect(&corpus->tally, corpus->names[0] != 0 && corpus->names[1] != 0, "the corpus has a definition and an import to be renamed", compilers);
        foreign_test_expect(&corpus->tally, !clang || strstr(compilers, "gcc") == 0 || (corpus->debug_cases == (1u << BUSTER_FOREIGN_CORPUS_DEBUG_CASES) - 1 && corpus->cut_sets != 0), "the corpus has each kind of debug section to be left out", "gcc and clang");
        foreign_corpus_rewrite_test(corpus);
        foreign_corpus_lone_sections(corpus);
        foreign_corpus_planted_collection(corpus);
        // The two programs' outputs have all of them, by either compiler.
        for (uint32_t part = 0; part < FOREIGN_CORPUS_PARTS; part += 1)
        {
            char what[64];
            snprintf(what, sizeof(what), "part %u, in %u outputs", part, corpus->parts[part]);
            foreign_test_expect(&corpus->tally, corpus->parts[part] != 0, "an output has each part of an operation to plant a fault in", what);
        }
        passed = foreign_test_report(&corpus->tally);
        free(programs);
    }
    if (corpus != 0 && corpus->directory[0] != 0 && !keep && passed)
    {
        char* remove[] = { (char*)"rm", (char*)"-rf", corpus->directory, 0 };
        test_run(remove, "/dev/null", "/dev/null");
    }
    else if (corpus != 0 && corpus->directory[0] != 0)
    {
        printf("test-foreign-corpus: the files are in %s\n", corpus->directory);
    }
    arena_release(&arena);
    free(corpus);
    return passed ? 0 : 1;
}
