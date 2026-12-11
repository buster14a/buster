// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// #4300, #4303, #4329 and #4246's linked programs, owned by c_tape_test.c. --cross-check uses Clang's linker for weak-symbol
// resolution and crosses caller/callee objects so a matching pair of tape ABI mistakes cannot hide a failure.

static bool tape_test_linked_command(const char* name, char* const* arguments)
{
    pid_t child = 0;
    int status = -1;
    fflush(NULL);
    bool ok = posix_spawnp(&child, arguments[0], NULL, NULL, arguments, environ) == 0;
    if (ok)
    {
        pid_t waited;
        do
        {
            waited = waitpid(child, &status, 0);
        }
        while (waited < 0 && errno == EINTR);
        ok = waited == child && WIFEXITED(status) && WEXITSTATUS(status) == 0;
    }
    if (!ok)
    {
        fprintf(stderr, "test-tape: linked %s: %s failed (wait status %d)\n", name, arguments[0], status);
    }
    return ok;
}

static bool tape_test_linked_object(const char* source, const char* object)
{
    TapeTestPaths paths;
    const int source_length = snprintf(paths.source, sizeof(paths.source), "%s", source);
    const int object_length = snprintf(paths.object, sizeof(paths.object), "%s", object);
    uint64_t size = 0;
    const bool fits = source_length > 0 && (size_t)source_length < sizeof(paths.source) && object_length > 0 && (size_t)object_length < sizeof(paths.object);
    uint8_t* const bytes = fits ? tape_test_objects(&paths, source, &size) : NULL;
    const bool ok = bytes != NULL;
    free(bytes);
    return ok;
}

static bool tape_test_linked(const TapeTestPaths* paths)
{
    char executable[sizeof(paths->object) + 32];
    char weak_object[sizeof(paths->object) + 32];
    char definition[sizeof(paths->object) + 32];
    char library[sizeof(paths->object) + 32];
    char tape[2][sizeof(paths->object) + 32];
    char oracle[2][sizeof(paths->object) + 32];
    snprintf(executable, sizeof(executable), "%s.linked", paths->object);
    snprintf(weak_object, sizeof(weak_object), "%s.weak.o", paths->object);
    snprintf(definition, sizeof(definition), "%s.definition.o", paths->object);
    snprintf(library, sizeof(library), "%s.definition.so", paths->object);
    for (uint32_t i = 0; i < 2u; i += 1)
    {
        snprintf(tape[i], sizeof(tape[i]), "%s.tape-%u.o", paths->object, i);
        snprintf(oracle[i], sizeof(oracle[i]), "%s.clang-%u.o", paths->object, i);
    }
    char* define[] = { (char*)"clang", (char*)"-c", (char*)"-fPIC", (char*)"tests/tape/linked/weak-definition.c", (char*)"-o", definition, NULL };
    char* shared[] = { (char*)"clang", (char*)"-shared", definition, (char*)"-o", library, NULL };
    bool ok = tape_test_linked_command("weak definition", define) && tape_test_linked_command("weak library", shared);
    tape_test_quiet = false;
    for (uint32_t pic = 0; pic < 2u && ok; pic += 1)
    {
        tape_test_pic = pic != 0;
        ok = tape_test_linked_object("tests/tape/linked/weak-address.c", weak_object);
        // Missing, supplied by another object, and supplied by a retained shared library; both PIC and non-PIC.
        for (uint32_t linked = 0; linked < 3u && ok; linked += 1)
        {
            char* link[] = { (char*)"clang", (char*)(pic != 0 ? "-pie" : "-no-pie"), (char*)"-Wl,--no-as-needed", weak_object,
                             (char*)"tests/tape/linked/weak-main.c", (char*)"-o", executable, linked == 1u ? definition : linked == 2u ? library : NULL, NULL };
            char* run[] = { executable, linked != 0 ? (char*)"defined" : NULL, NULL };
            ok = tape_test_linked_command("weak address link", link) && tape_test_linked_command("weak address execution", run);
        }
    }
    // Objects with flexible array members their initializers give elements (#4699), in a PIC library the tape path
    // builds: a non-PIC executable's copy relocations copy as many bytes as their symbols' sizes say.
    if (ok)
    {
        tape_test_pic = true;
        ok = tape_test_linked_object("tests/tape/linked/flexible-definition.c", weak_object);
        char* flexible_library[] = { (char*)"clang", (char*)"-shared", weak_object, (char*)"-o", library, NULL };
        char* flexible_link[] = { (char*)"clang", (char*)"-no-pie", (char*)"tests/tape/linked/flexible-main.c", library, (char*)"-o", executable, NULL };
        char* flexible_run[] = { executable, NULL };
        ok = ok && tape_test_linked_command("flexible library", flexible_library) && tape_test_linked_command("flexible executable", flexible_link) &&
             tape_test_linked_command("flexible copies", flexible_run);
    }
    tape_test_pic = false;
    // Record varargs (#4303), records with members of aligned typedefs' types passed, returned and shared (#4329),
    // 128-bit integers and __float128 passed, returned, fetched by va_arg and given to libgcc's helpers (#4246), and
    // objects in a section both units name with constructors and destructors of both units (#4252), beside #4252's
    // own 128-bit values passed, returned, divided and passed for parameters of other types; and records of eightbytes
    // with no class (empty records, unnamed bit-fields, #4694, #4698) and with flexible array members (#4695) passed and
    // returned, and packed records with zero-width bit-fields (#4696) and records holding packed ones whose members land
    // off their alignment (#4697), laid out, passed and returned; preserve_most's functions, whose optimized callers
    // keep values in the registers the convention keeps and whose frames the unwinder walks; and conditionals whose
    // result is an object after a narrower first arm (__float128's helpers).
    static const char* const programs[][3] = {
        { "variadic record", "tests/tape/linked/va-records-caller.c", "tests/tape/linked/va-records-callee.c" },
        { "aligned typedef record", "tests/tape/linked/aligned-typedef-caller.c", "tests/tape/linked/aligned-typedef-callee.c" },
        { "128-bit integer", "tests/tape/linked/int128-caller.c", "tests/tape/linked/int128-callee.c" },
        { "__float128", "tests/tape/linked/float128-caller.c", "tests/tape/linked/float128-callee.c" },
        { "a conditional's object after a narrower first arm", "tests/tape/linked/object-arms-caller.c", "tests/tape/linked/object-arms-callee.c" },
        { "128-bit values", "tests/tape/linked/wide-caller.c", "tests/tape/linked/wide-callee.c" },
        { "sections and constructors", "tests/tape/linked/structors-caller.c", "tests/tape/linked/structors-callee.c" },
        { "record classes", "tests/tape/linked/record-classes-caller.c", "tests/tape/linked/record-classes-callee.c" },
        { "packed records", "tests/tape/linked/packed-records-caller.c", "tests/tape/linked/packed-records-callee.c" },
        { "preserve_most", "tests/tape/linked/preserve-most-caller.c", "tests/tape/linked/preserve-most-callee.c" },
        { "complex floating ABI", "tests/tape/linked/complex-caller.c", "tests/tape/linked/complex-callee.c" },
        { "records of 16-bit floating types and _BitInts", "tests/tape/linked/small-types-caller.c", "tests/tape/linked/small-types-callee.c" },
        { "_BitInt parameters and results", "tests/tape/linked/bitints-caller.c", "tests/tape/linked/bitints-callee.c" },
    };
    for (uint32_t program = 0; program < sizeof(programs) / sizeof(programs[0]) && ok; program += 1)
    {
        const char* const* const sources = programs[program] + 1;
        for (uint32_t i = 0; i < 2u && ok; i += 1)
        {
            ok = tape_test_linked_object(sources[i], tape[i]);
        }
        for (uint32_t optimization = 0; optimization < 2u && ok; optimization += 1)
        {
            for (uint32_t i = 0; i < 2u && ok; i += 1)
            {
                char* compile[] = { (char*)"clang", (char*)"-c", (char*)(optimization == 0 ? "-O0" : "-O2"), (char*)"-fwrapv", (char*)sources[i], (char*)"-o", oracle[i], NULL };
                ok = tape_test_linked_command(programs[program][0], compile);
            }
            // Each mixed pair, plus the same-compiler controls, must agree with the source's semantic checks.
            for (uint32_t pair = 0; pair < 4u && ok; pair += 1)
            {
                char* link[] = { (char*)"clang", (char*)"-no-pie", (pair & 1u) != 0 ? oracle[0] : tape[0], (pair & 2u) != 0 ? oracle[1] : tape[1], (char*)"-o", executable, NULL };
                char* run[] = { executable, NULL };
                ok = tape_test_linked_command(programs[program][0], link) && tape_test_linked_command(programs[program][0], run);
            }
        }
    }
    // #4734: the path's functions unwound from each of their instructions, returns among them, with PIC and without; and
    // clang's -O0 object of the same source as the control.
    for (uint32_t side = 0; side < 3u && ok; side += 1)
    {
        tape_test_pic = side == 1u;
        if (side < 2u)
        {
            ok = tape_test_linked_object("tests/tape/linked/unwind-callee.c", tape[0]);
        }
        else
        {
            char* compile[] = { (char*)"clang", (char*)"-c", (char*)"-O0", (char*)"tests/tape/linked/unwind-callee.c", (char*)"-o", tape[0], NULL };
            ok = tape_test_linked_command("unwinding", compile);
        }
        char* link[] = { (char*)"clang", (char*)(side == 1u ? "-pie" : "-no-pie"), (char*)"tests/tape/linked/unwind-caller.c", tape[0], (char*)"-o", executable, NULL };
        char* run[] = { executable, NULL };
        ok = ok && tape_test_linked_command("unwinding", link) && tape_test_linked_command("unwinding", run);
    }
    // #4702: a library of the path's -fPIC object whose thread-locals don't fit the static TLS block's surplus (1 MB),
    // loaded by dlopen, which refuses a library marked DF_STATIC_TLS: general-dynamic accesses, as clang's -fPIC has
    // them; and the same object linked into an executable, whose link relaxes them, read by four threads.
    tape_test_pic = true;
    tape_test_library = true;
    ok = ok && tape_test_linked_object("tests/tape/linked/tls-library.c", tape[0]);
    tape_test_library = false;
    tape_test_pic = false;
    {
        char* shared[] = { (char*)"clang", (char*)"-shared", tape[0], (char*)"-o", library, NULL };
        char* loader[] = { (char*)"clang", (char*)"tests/tape/linked/tls-loader.c", (char*)"-ldl", (char*)"-lpthread", (char*)"-o", executable, NULL };
        char* load[] = { executable, library, NULL };
        ok = ok && tape_test_linked_command("thread-locals in a library", shared) && tape_test_linked_command("thread-locals in a library", loader) &&
             tape_test_linked_command("thread-locals in a library", load);
        char* linked[] = { (char*)"clang", (char*)"-DTLS_LINKED", (char*)"tests/tape/linked/tls-loader.c", tape[0], (char*)"-lpthread", (char*)"-o", executable, NULL };
        char* run[] = { executable, NULL };
        ok = ok && tape_test_linked_command("thread-locals linked", linked) && tape_test_linked_command("thread-locals linked", run);
    }
    tape_test_quiet = true;
    tape_test_pic = false;
    (void)unlink(executable);
    (void)unlink(weak_object);
    (void)unlink(definition);
    (void)unlink(library);
    for (uint32_t i = 0; i < 2u; i += 1)
    {
        (void)unlink(tape[i]);
        (void)unlink(oracle[i]);
    }
    if (ok)
    {
        printf("test-tape: weak addresses matched absent, object and shared definitions with PIC and without; a non-PIC executable copied a library's objects with flexible array members whole; record varargs, aligned typedefs' records, 128-bit integers, __float128, 128-bit values, sections with constructors, records' classes, packed records, preserve_most's registers and unwinding and conditionals' objects after a narrower arm matched Clang -O0/-O2 across caller/callee pairs; every instruction unwound to its callers; -fPIC's thread-locals loaded by dlopen\n");
    }
    return ok;
}
