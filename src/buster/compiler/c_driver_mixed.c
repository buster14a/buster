// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The C driver's links (#1120, #5001): the unit scheduler keeps C and assembly objects in memory, then the ordinary
// foreign resolver consumes them beside files and archives in argv order, with the libraries' version checks
// (ForeignCommand.library_versions, #1590). A link of C units alone is one too, of one unit's object or several's.

// The interpreter GCC's driver names for a dynamic executable (its -dynamic-linker), which a link of C units alone
// names too.
#define BUSTER_DYNAMIC_INTERPRETER "/lib64/ld-linux-x86-64.so.2"

// `index` is the command's matcher for its target (CheckUnitsRun.assembly_index, #4229), null where it couldn't be made.
static int check_driver_assembly(const CheckDriverCommand* command, const PPOptions* preprocessing, CheckUnitsUnit* unit,
                                 CheckUnitsLane* lane, const X86MatchIndex* index, FILE* errors)
{
    PPOptions options = *preprocessing;
    // The C lane's file cache was configured for C tokenization, not assembly punctuation. The preprocessor owns
    // this unit's files instead; its intern table and Preprocessor are the lane's, never the standalone adapter's statics.
    options.files = NULL;
    options.semantic_pragmas = false;
    // Nor does it start from the lane's root image, which is a C unit's prelude's (#3070).
    options.root = NULL;
    const bool preprocess = unit->kind == CHECK_DRIVER_INPUT_ASSEMBLY_CPP;
    const char* output = command->output != NULL ? command->output : unit->object;
    String8 source = { 0 };
    bool ready = true;
    if (preprocess)
    {
        ready = asm_preprocess_unit(unit->path, options, &lane->arena, &source, &lane->identifiers, &lane->pp,
                                    &unit->dependency, &lane->kept, command->output, errors, &unit->fatal);
    }
    else if (strcmp(unit->path, "-") == 0)
    {
        source = options.stdin_source;
        ready = options.stdin_ready && source.length <= BUSTER_ASM_MAX_SOURCE;
    }
    else
    {
        ready = asm_read_file(unit->path, &lane->arena, &source);
    }
    int result = 1;
    if (!ready || index == NULL)
    {
        fprintf(errors, "%s: unable to initialize or read assembly input (I/O, memory, or 32-bit source-offset implementation limit)\n", unit->path);
    }
    else
    {
        const AsmOptions assembly = { .intel = command->assembly_intel };
        AsmResult assembled = asm_assemble(source, index, assembly, &lane->arena);
        if (assembled.error != NULL)
        {
            asm_diagnostic_to(errors, unit->path, source, assembled, preprocess);
        }
        else if (!command->emit_object && !command->link)
        {
            result = 0;
        }
        else
        {
            const Object object = asm_object(&assembled, foreign_string(unit->path), &lane->arena);
            const bool written = object.error == OBJECT_ERROR_NONE &&
                (command->link ? check_units_keep_object(&unit->kept, &object) :
                 output != NULL && check_driver_write_output(output, object.bytes, object.size));
            result = written ? 0 : 1;
            if (!written)
            {
                fprintf(errors, "%s: unable to build or write ELF object\n", unit->path);
            }
        }
    }
    return result;
}

// The foreign objects' link of the command's units' objects, the link inputs and the C runtime's files. On the
// command's flow's lanes, or without `lanes` (a link of one unit the tape path compiled, before the command's session,
// #3817) on the calling thread alone. With `quiet` a link that fails prints nothing, for a caller that then links
// another way.
static bool check_driver_mixed_link(const CheckDriverCommand* command, const CheckUnitsUnit* units, uint32_t count, CheckProgramLanes* lanes, bool quiet)
{
    const CheckDriverLibraries* libraries = command->libraries;
    Runtime runtime = { 0 };
    const RuntimeError discovered = runtime_discover_inputs(&runtime, command->runtime_kind);
    ForeignDriverRun run = { .begin = foreign_driver_now(), .result = 1 };
    run.arena = arena_reserve(UINT64_C(1) << 36);
    run.names = arena_reserve(UINT64_C(1) << 34);
    const uint64_t capacity = (uint64_t)libraries->argument_count + RUNTIME_OBJECTS + BUSTER_RUNTIME_ARCHIVES + 2;
    ForeignArgument* arguments = BUSTER_ARENA_PUSH_ARRAY(&run.arena, ForeignArgument, capacity);
    const uint32_t defaults = (uint32_t)BUSTER_ARRAY_LENGTH(runtime_library_directories);
    String8* directories = BUSTER_ARENA_PUSH_ARRAY(&run.arena, String8, (uint64_t)libraries->directory_count + defaults + 2);
    char native_lib64[BUSTER_RUNTIME_PATH_BYTES];
    const int native_length = runtime.gcc_directory.length != 0 ? snprintf(native_lib64, sizeof(native_lib64), "%.*s/../../../../lib64",
                                                                         (int)runtime.gcc_directory.length, runtime.gcc_directory.pointer) : 0;
    const bool native_directory = runtime.gcc_directory.length != 0 && native_length > 0 && (uint64_t)native_length < sizeof(native_lib64);
    // The entry, and the names the full pipeline's own linker needed defined that the units' objects don't name (#3817,
    // CheckUnitsKept.required): undefined names of the command's, as -u's are.
    uint64_t required = 0;
    uint64_t system = 0;
    for (uint32_t i = 0; i < count; i += 1)
    {
        required += units[i].kept.required_count;
        system += units[i].kept.system_count;
    }
    String8* undefined = BUSTER_ARENA_PUSH_ARRAY(&run.arena, String8, required + 1 + libraries->undefined_count);
    // The names a system header declared in the units, for the error about one the link leaves undefined
    // (ForeignDriver.system_names).
    String8* system_names = BUSTER_ARENA_PUSH_ARRAY(&run.arena, String8, system + 1);
    run.succeeded = discovered == RUNTIME_ERROR_NONE && arguments != NULL && directories != NULL && undefined != NULL && system_names != NULL &&
                    run.names.base != NULL;
    if (discovered != RUNTIME_ERROR_NONE && !quiet)
    {
        fprintf(stderr, "error: can't find the C runtime inputs%s%s\n", runtime.failed_file[0] != 0 ? ": " : "", runtime.failed_file);
    }
    else if (!run.succeeded && !quiet)
    {
        fprintf(stderr, "fatal error: can't reserve mixed-input linker memory\n");
    }
    uint32_t used = 0;
    if (run.succeeded)
    {
        // The C runtime's files as GCC's driver selects them: the foreign resolver owns
        // these files' symbol resolution and archive extraction. Startup precedes the user's argv-ordered inputs.
        // -nostartfiles/-nostdlib leave the startup objects out (#5039).
        for (uint32_t i = RUNTIME_OBJECT_START; i <= RUNTIME_OBJECT_BEGIN; i += 1)
        {
            if (runtime.object_paths[i].length != 0 && !libraries->no_startup_files)
            {
                arguments[used++] = (ForeignArgument){ .name = runtime.object_paths[i] };
            }
        }
        const uint32_t user_begin = used;
        memcpy(arguments + used, libraries->arguments, (uint64_t)libraries->argument_count * sizeof(*arguments));
        used += libraries->argument_count;
        for (uint32_t i = 0; i < count; i += 1)
        {
            if (units[i].kind != CHECK_DRIVER_INPUT_LINK)
            {
                arguments[user_begin + command->inputs[i].argument].bytes = units[i].kept.object;
                run.succeeded &= units[i].kept.object.pointer != NULL;
            }
        }
        // -nodefaultlibs/-nostdlib leave the default libraries out (#5039); the user's own -l inputs stay.
        if (!libraries->no_default_libs)
        {
            for (uint32_t i = 0; i < runtime.archive_count; i += 1)
            {
                arguments[used++] = (ForeignArgument){ .name = runtime.archives[i].path };
            }
            if (runtime.gcc_s_path.length != 0)
            {
                arguments[used++] = (ForeignArgument){ .name = runtime.gcc_s_path, .flags = BUSTER_FOREIGN_INPUT_AS_NEEDED };
            }
            if (runtime.libc_script.length != 0)
            {
                arguments[used++] = (ForeignArgument){ .name = runtime.libc_script };
            }
        }
        for (uint32_t i = RUNTIME_OBJECT_END; i < RUNTIME_OBJECTS; i += 1)
        {
            if (!libraries->no_startup_files)
            {
                arguments[used++] = (ForeignArgument){ .name = runtime.object_paths[i] };
            }
        }
        memcpy(directories, libraries->directories, (uint64_t)libraries->directory_count * sizeof(*directories));
        directories[libraries->directory_count] = runtime.gcc_directory;
        const uint32_t system_begin = libraries->directory_count + 1 + native_directory;
        if (native_directory)
        {
            directories[libraries->directory_count + 1] = (String8){ .pointer = native_lib64, .length = (uint64_t)native_length };
        }
        for (uint32_t i = 0; i < defaults; i += 1)
        {
            directories[system_begin + i] = foreign_string(runtime_library_directories[i]);
        }
        // A shared library (-shared, #2101) has no entry point unless -e names one, as link-foreign's has it, and its
        // -soname's DT_SONAME.
        const bool shared = command->runtime_kind == RUNTIME_KIND_SHARED;
        const bool entry = libraries->linker.entry.pointer != NULL || !shared;
        const String8 entry_name = libraries->linker.entry.pointer != NULL ? libraries->linker.entry : shared ? (String8){ 0 } : foreign_string("_start");
        uint32_t undefined_count = entry ? 1 : 0;
        undefined[0] = entry_name;
        uint32_t system_count = 0;
        for (uint32_t i = 0; i < count; i += 1)
        {
            for (uint32_t r = 0; r < units[i].kept.required_count; r += 1)
            {
                undefined[undefined_count] = units[i].kept.required[r];
                undefined_count += 1;
            }
            for (uint32_t n = 0; n < units[i].kept.system_count; n += 1)
            {
                system_names[system_count] = units[i].kept.system[n];
                system_count += 1;
            }
        }
        // The command line's -u names (#5039), strong references like the units' required ones.
        for (uint32_t i = 0; i < libraries->undefined_count; i += 1)
        {
            undefined[undefined_count] = libraries->undefined[i];
            undefined_count += 1;
        }
        // A command whose link was the kept units' before the tape path (#3817) keeps that link's interpreter, GCC's
        // A link of C units alone keeps the interpreter the full pipeline's own linker named before #5001, GCC's
        // driver's name for it; a command of mixed inputs the one libc.so's script names, as before.
        const bool direct = !command->mixed_inputs || command->tape_keyed;
        const bool named = direct && runtime_kind_is_dynamic_executable(command->runtime_kind);
        run.driver = (ForeignDriver){
            .command = {
                .arguments = arguments,
                .argument_count = used,
                .directories = directories,
                .directory_count = system_begin + defaults,
                .undefined = undefined,
                .undefined_count = undefined_count,
                // The libraries' versions checked as glibc's loader checks them (#1590).
                .library_versions = true,
                // A shared library under the user's -static refused, needed or not, as GNU ld refuses it.
                .static_refuses_libraries = true,
                .output_shared = shared,
                // GNU ld's DT_NEEDED search looks in -rpath's directories first (#4325).
                .runpath = libraries->linker.runpath,
                .rpath_link = libraries->linker.rpath_link,
                // The command's --version-script and --dynamic-list files (#5039), read by the link itself.
                .version_scripts = libraries->version_scripts,
                .version_script_count = libraries->version_script_count,
                .dynamic_lists = libraries->dynamic_lists,
                .dynamic_list_count = libraries->dynamic_list_count,
            },
            .output = foreign_string(command->output != NULL ? command->output : "a.out"),
            .entry = entry_name,
            .entry_given = libraries->linker.entry.pointer != NULL,
            .soname = shared ? libraries->soname : (String8){ 0 },
            .interpreter = named ? foreign_string(BUSTER_DYNAMIC_INTERPRETER) : (String8){ 0 },
            .linker = libraries->linker,
            .kind = command->runtime_kind,
            .quiet = quiet,
            // The forwarded link options (#5039): section GC, exported and stripped output, and the needed
            // libraries' reference check's refusal, as link-foreign's own command line takes them.
            .gc = libraries->linker.gc_sections,
            .export_dynamic = libraries->linker.export_dynamic,
            .strip_all = libraries->linker.strip_all,
            .strip_debug = libraries->linker.strip_debug,
            .refuse_shlib_undefined = libraries->linker.refuse_shlib_undefined,
            // -z defs/--no-undefined's own-references check (#5043), as the raw command takes it.
            .no_undefined = libraries->linker.no_undefined,
            .c_driver = true,
            .system_names = system_names,
            .system_name_count = system_count,
        };
    }
    bool result = false;
    if (run.succeeded && lanes == NULL)
    {
        run.most = 1;
        run.session_lanes = 1;
        run.arguments_end = foreign_driver_now();
        run.lanes_end = run.arguments_end;
        const Lane group = lane_alone();
        lane_flow_begin(&run.flow);
        run.result = foreign_driver_link(&run);
        lane_flow_end(&run.flow);
        lane_restore(group);
        result = run.result == 0;
    }
    else if (run.succeeded)
    {
        WorkerBudgetLease lease = { .control = -1, .reply = -1, .child = -1 };
        run.most = check_units_slots(lanes->budget, lanes->lanes, &lease);
        // The lanes its objects pay for (foreign_driver_lanes), at most the lease's, as link-foreign's own: every lane
        // costs its syncs, and a lane short of a CPU about a millisecond each (#2545).
        run.driver.lanes = 0;
        run.arguments_end = foreign_driver_now();
        // Enter the nested flow on EVERY session lane, including those outside the lease. Its inner rounds narrow
        // to the lease; the others stay parked. A narrowed outer group would let the session settle widen past it.
        const uint32_t session_lanes = lane_flow_lanes(&lanes->units_flow->rounds);
        lane_flow_round_begin(&lanes->units_flow->rounds, CHECK_UNITS_ROUND_FOREIGN, &run, session_lanes);
        foreign_driver_flow(&run);
        lane_flow_round_end(&lanes->units_flow->rounds);
        check_units_slots_back(lanes->units_flow, &lease);
        result = run.result == 0;
        // foreign_driver_link released run's arenas; the unit objects and discovered paths live until now.
    }
    else
    {
        arena_release(&run.names);
        arena_release(&run.arena);
    }
    runtime_release(&runtime);
    return result;
}

