// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// A C-only source command whose -l names an archive (or a relocatable object, or a static link's script) takes the
// mixed inputs' route before compiling, each such library by the path found; one that names shared libraries alone
// stays a C command's (#1470). Both routes are the foreign objects' link (#5001). This probe reads no source or
// archive member.
static bool check_driver_library_archive(const char* path, bool named_archive, bool static_only)
{
    const int file = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC | O_NOCTTY);
    struct stat status;
    // An archive's magic, or an ELF file's identification and e_type.
    uint8_t header[EI_NIDENT + sizeof(uint16_t)];
    uint32_t used = 0;
    const bool regular = file >= 0 && fstat(file, &status) == 0 && S_ISREG(status.st_mode) && status.st_size > 0;
    while (regular && used < sizeof(header))
    {
        const ssize_t count = read(file, header + used, sizeof(header) - used);
        if (count > 0)
        {
            used += (uint32_t)count;
        }
        else if (count == 0 || errno != EINTR)
        {
            break;
        }
    }
    if (file >= 0)
    {
        close(file);
    }
    // Empty archives add nothing and keep the C command's route. A selected .a can also be a GNU ld script
    // naming archives (glibc's libm.a), which the foreign reader expands. Probe magic as well as the search's suffix:
    // -l:FILE can name an archive under any filename. A failed read stays with the ordinary importer's diagnostic.
    const uint32_t magic_length = sizeof(BUSTER_IMPORT_ARCHIVE_MAGIC) - 1;
    const bool read = regular && (used == sizeof(header) || used == (uint64_t)status.st_size);
    const bool magic = used >= magic_length && memcmp(header, BUSTER_IMPORT_ARCHIVE_MAGIC, magic_length) == 0;
    const bool thin = used >= magic_length && memcmp(header, BUSTER_IMPORT_THIN_ARCHIVE_MAGIC, magic_length) == 0;
    const bool empty = magic && status.st_size == (off_t)magic_length;
    // -l:FILE also takes a relocatable object, which GNU ld links; and a static link
    // takes a script whatever it names, as the foreign reader expands it. Only a shared library stays, which the
    // link refuses in a static link as GNU ld and lld do.
    const bool elf = used == sizeof(header) && memcmp(header, ELFMAG, SELFMAG) == 0;
    const uint16_t type = elf ? (uint16_t)(header[EI_NIDENT] | (header[EI_NIDENT + 1] << 8)) : 0;
    const bool relocatable = elf && type == ET_REL;
    const bool script = static_only && !elf && !magic && !thin;
    return read && !empty && (named_archive || magic || thin || relocatable || script);
}

static bool check_driver_named_archives(CheckDriverLibraries* libraries, RuntimeKind kind, Arena* arena, bool* mixed)
{
    Runtime runtime = { 0 };
    const RuntimeError discovered = runtime_discover_inputs(&runtime, kind);
    bool ready = discovered == RUNTIME_ERROR_NONE;
    if (!ready)
    {
        fprintf(stderr, "error: can't find the C runtime inputs%s%s\n", runtime.failed_file[0] != 0 ? ": " : "", runtime.failed_file);
    }
    // A -l name an earlier one repeats under the same -Bstatic finds the same file (#4210): it takes the first one's
    // route, rewritten to the same path, with no search or probe of its own. The names are the arguments' before any
    // is rewritten.
    const uint32_t count = libraries->argument_count;
    const uint8_t searched = BUSTER_FOREIGN_INPUT_LIBRARY | BUSTER_FOREIGN_INPUT_STATIC;
    String8* names = ready ? BUSTER_ARENA_PUSH_ARRAY(arena, String8, (uint64_t)count + 1) : NULL;
    uint8_t* kinds = ready ? BUSTER_ARENA_PUSH_ARRAY(arena, uint8_t, (uint64_t)count + 1) : NULL;
    for (uint32_t i = 0; names != NULL && kinds != NULL && i < count; i += 1)
    {
        names[i] = libraries->arguments[i].name;
        kinds[i] = libraries->arguments[i].flags & searched;
    }
    const uint32_t* first = names != NULL && kinds != NULL ? runtime_names_first(names, kinds, count, arena) : NULL;
    ready = ready && first != NULL;
    for (uint32_t i = 0; ready && i < count; i += 1)
    {
        ForeignArgument* argument = &libraries->arguments[i];
        const ForeignArgument* earlier = &libraries->arguments[first[i]];
        if ((kinds[i] & BUSTER_FOREIGN_INPUT_LIBRARY) != 0 && first[i] != i)
        {
            argument->name = earlier->name;
            argument->flags = (earlier->flags & BUSTER_FOREIGN_INPUT_LIBRARY) != 0 ? argument->flags : (uint8_t)(argument->flags & ~BUSTER_FOREIGN_INPUT_LIBRARY);
        }
        else if ((kinds[i] & BUSTER_FOREIGN_INPUT_LIBRARY) != 0)
        {
            const bool static_only = (argument->flags & BUSTER_FOREIGN_INPUT_STATIC) != 0;
            char path[BUSTER_RUNTIME_PATH_BYTES];
            bool archive = false;
            const bool found = runtime_libraries_find(&runtime, argument->name, libraries->directories, libraries->directory_count, path, &archive,
                                                      static_only);
            if (found && check_driver_library_archive(path, archive, static_only))
            {
                const uint64_t length = strlen(path);
                char* copy = arena_push(arena, length + 1, 1);
                ready = copy != NULL;
                if (ready)
                {
                    memcpy(copy, path, length + 1);
                    argument->name = (String8){ .pointer = copy, .length = length };
                    argument->flags &= (uint8_t)~BUSTER_FOREIGN_INPUT_LIBRARY;
                    *mixed = true;
                }
            }
        }
    }
    if (discovered == RUNTIME_ERROR_NONE && first == NULL)
    {
        arena_report_failure(stderr, "the libraries' names", (uint64_t)count * (sizeof(String8) + 1));
    }
    runtime_release(&runtime);
    return ready;
}
