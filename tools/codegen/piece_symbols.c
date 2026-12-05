// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A source piece can see an inline function or an initialized object also seen by
// other pieces. Give the definition one owner so that their references agree on
// its address. Only the owner emits storage, and the join restores local linkage.
#include <llvm-c/Analysis.h>
#include <llvm-c/BitReader.h>
#include <llvm-c/BitWriter.h>
#include <llvm-c/Comdat.h>
#include <llvm-c/Core.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern void split_delete_blocks(LLVMValueRef function);

typedef struct Symbol Symbol;
struct Symbol
{
    char* name;
    int piece;
    bool local;
};

static void fail(const char* message, const char* detail)
{
    fprintf(stderr, "piece-symbols: %s: %s\n", message, detail);
    exit(EXIT_FAILURE);
}

static FILE* open_file(const char* path, const char* mode)
{
    FILE* file = fopen(path, mode);
    if (file == NULL)
    {
        fail("could not open", path);
    }
    return file;
}

static void close_file(FILE* file, const char* path)
{
    if (ferror(file) || fclose(file) != 0)
    {
        fail("could not write", path);
    }
}

static const char* value_name(LLVMValueRef value)
{
    size_t length = 0;
    return LLVMGetValueName2(value, &length);
}

static bool shared(LLVMValueRef value)
{
    return !LLVMIsDeclaration(value) && LLVMGetLinkage(value) != LLVMPrivateLinkage &&
        LLVMGetLinkage(value) != LLVMAvailableExternallyLinkage && strncmp(value_name(value), "llvm.", 5) != 0;
}

static LLVMValueRef first_value(LLVMModuleRef module, bool functions)
{
    return functions ? LLVMGetFirstFunction(module) : LLVMGetFirstGlobal(module);
}

static LLVMValueRef next_value(LLVMValueRef value, bool functions)
{
    return functions ? LLVMGetNextFunction(value) : LLVMGetNextGlobal(value);
}

static void inventory(LLVMModuleRef module, const char* path)
{
    FILE* file = open_file(path, "w");
    for (int kind = 0; kind < 2; kind += 1)
    {
        for (LLVMValueRef value = first_value(module, kind == 0); value != NULL; value = next_value(value, kind == 0))
        {
            if (shared(value))
            {
                fprintf(file, "%c %s\n", LLVMGetLinkage(value) == LLVMInternalLinkage ? 'l' : 'e', value_name(value));
            }
        }
    }
    close_file(file, path);
}

static int compare_names(const void* left, const void* right)
{
    return strcmp(((const Symbol*)left)->name, ((const Symbol*)right)->name);
}

static int compare_pieces(const void* left, const void* right)
{
    int order = compare_names(left, right);
    return order != 0 ? order : ((const Symbol*)left)->piece - ((const Symbol*)right)->piece;
}

static Symbol* read_symbols(char* const* paths, int count, size_t* length)
{
    Symbol* symbols = NULL;
    size_t capacity = 0;
    char* line = NULL;
    size_t line_size = 0;
    *length = 0;
    for (int piece = 0; piece < count; piece += 1)
    {
        FILE* file = open_file(paths[piece], "r");
        ssize_t size = 0;
        while ((size = getline(&line, &line_size, file)) >= 0)
        {
            if (size < 4 || (line[0] != 'l' && line[0] != 'e') || line[1] != ' ' || line[size - 1] != '\n')
            {
                fail("invalid symbol inventory", paths[piece]);
            }
            line[size - 1] = '\0';
            if (*length == capacity)
            {
                capacity = capacity == 0 ? 1024 : 2 * capacity;
                symbols = realloc(symbols, capacity * sizeof(*symbols));
                if (symbols == NULL)
                {
                    fail("out of memory", paths[piece]);
                }
            }
            symbols[*length] = (Symbol){strdup(line + 2), piece, line[0] == 'l'};
            if (symbols[*length].name == NULL)
            {
                fail("out of memory", paths[piece]);
            }
            *length += 1;
        }
        close_file(file, paths[piece]);
    }
    free(line);
    return symbols;
}

static void free_symbols(Symbol* symbols, size_t count)
{
    for (size_t i = 0; i < count; i += 1)
    {
        free(symbols[i].name);
    }
    free(symbols);
}

static void ownership(const char* directory, int count, char** paths)
{
    size_t length = 0;
    Symbol* symbols = read_symbols(paths, count, &length);
    qsort(symbols, length, sizeof(*symbols), compare_pieces);
    FILE** owners = calloc((size_t)count, sizeof(*owners));
    char (*names)[4096] = calloc((size_t)count, sizeof(*names));
    if (owners == NULL || names == NULL)
    {
        fail("out of memory", directory);
    }
    for (int piece = 0; piece < count; piece += 1)
    {
        if (snprintf(names[piece], sizeof(names[piece]), "%s/owners%d.txt", directory, piece) >= (int)sizeof(names[piece]))
        {
            fail("path too long", directory);
        }
        owners[piece] = open_file(names[piece], "w");
    }
    char path[4096];
    if (snprintf(path, sizeof(path), "%s/private.txt", directory) >= (int)sizeof(path))
    {
        fail("path too long", directory);
    }
    FILE* private_names = open_file(path, "w");
    for (size_t i = 0; i < length;)
    {
        size_t end = i + 1;
        while (end < length && strcmp(symbols[i].name, symbols[end].name) == 0)
        {
            end += 1;
        }
        if (end > i + 1)
        {
            if (symbols[i].local)
            {
                fprintf(private_names, "%s\n", symbols[i].name);
            }
            for (size_t j = i; j < end; j += 1)
            {
                if (symbols[i].local != symbols[j].local)
                {
                    fail("inconsistent linkage across pieces", symbols[i].name);
                }
                fprintf(owners[symbols[j].piece], "%c %s\n", j == i ? 'l' : 'e', symbols[j].name);
            }
        }
        i = end;
    }
    for (int piece = 0; piece < count; piece += 1)
    {
        close_file(owners[piece], names[piece]);
    }
    close_file(private_names, path);
    free(names);
    free(owners);
    free_symbols(symbols, length);
}

static void rename_private(LLVMValueRef value, const char* prefix)
{
    const char* name = value_name(value);
    const size_t size = strlen(prefix) + 1 + strlen(name) + 1;
    char* fresh = malloc(size);
    if (fresh == NULL)
    {
        fail("out of memory", name);
    }
    snprintf(fresh, size, "%s.%s", prefix, name);
    LLVMSetValueName2(value, fresh, size - 1);
    free(fresh);
}

static void normalize(LLVMModuleRef module, const char* prefix, char** path)
{
    size_t count = 0;
    Symbol* symbols = read_symbols(path, 1, &count);
    for (int kind = 0; kind < 2; kind += 1)
    {
        for (LLVMValueRef value = first_value(module, kind == 0); value != NULL; value = next_value(value, kind == 0))
        {
            LLVMLinkage linkage = LLVMGetLinkage(value);
            if (linkage == LLVMPrivateLinkage)
            {
                rename_private(value, prefix);
            }
            else if (shared(value))
            {
                Symbol key = {(char*)value_name(value), 0, false};
                const Symbol* owner = count == 0 ? NULL : bsearch(&key, symbols, count, sizeof(*symbols), compare_names);
                if (owner != NULL)
                {
                    const bool local = linkage == LLVMInternalLinkage;
                    if (local)
                    {
                        LLVMSetLinkage(value, LLVMExternalLinkage);
                        LLVMSetVisibility(value, LLVMHiddenVisibility);
                        LLVMSetUnnamedAddress(value, LLVMNoUnnamedAddr);
                    }
                    if (!owner->local)
                    {
                        LLVMSetComdat(value, NULL);
                        if (kind == 0 && local)
                        {
                            LLVMSetLinkage(value, LLVMAvailableExternallyLinkage);
                        }
                        else
                        {
                            LLVMSetLinkage(value, linkage == LLVMWeakAnyLinkage || linkage == LLVMWeakODRLinkage ?
                                LLVMExternalWeakLinkage : LLVMExternalLinkage);
                            LLVMSetSection(value, "");
                            LLVMGlobalClearMetadata(value);
                            if (kind == 0)
                            {
                                split_delete_blocks(value);
                                LLVMSetPersonalityFn(value, NULL);
                            }
                            else
                            {
                                LLVMSetInitializer(value, NULL);
                            }
                        }
                    }
                }
            }
        }
    }
    free_symbols(symbols, count);
}

int main(int argc, char** argv)
{
    int result = EXIT_SUCCESS;
    if (argc >= 4 && strcmp(argv[1], "owners") == 0)
    {
        ownership(argv[2], argc - 3, argv + 3);
    }
    else if ((argc == 4 && strcmp(argv[1], "inventory") == 0) || (argc == 6 && strcmp(argv[1], "normalize") == 0))
    {
        LLVMMemoryBufferRef input = NULL;
        LLVMContextRef context = LLVMContextCreate();
        LLVMModuleRef module = NULL;
        if (LLVMCreateMemoryBufferWithContentsOfFile(argv[2], &input, NULL) != 0 ||
            LLVMParseBitcodeInContext2(context, input, &module) != 0)
        {
            fail("could not read bitcode", argv[2]);
        }
        if (argc == 4)
        {
            inventory(module, argv[3]);
        }
        else
        {
            normalize(module, argv[3], argv + 4);
            char* message = NULL;
            if (LLVMVerifyModule(module, LLVMReturnStatusAction, &message) != 0)
            {
                fail("invalid normalized IR", message);
            }
            LLVMDisposeMessage(message);
            result = LLVMWriteBitcodeToFile(module, argv[5]) == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
        }
        LLVMDisposeModule(module);
        LLVMDisposeMemoryBuffer(input);
        LLVMContextDispose(context);
    }
    else
    {
        fail("usage", "piece-symbols inventory INPUT.bc OUTPUT | owners DIRECTORY INVENTORY... | normalize INPUT.bc PREFIX OWNERS OUTPUT.bc");
    }
    return result;
}
