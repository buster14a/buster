// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Which module uses what of which other one (#6269, docs/modules.md):
//
//   modules check [PROGRAM...]            every use of another module's name is one that the table allows. With
//                                         --before TABLE also: no circle is new, and none is in more programs. A hook that
//                                         is new or in more programs has a new reason, and hooks lead nowhere new. With
//                                         --area NAME only what that area's modules use counts. In an area with tests the
//                                         #include lines are looked at too
//   modules uses [PROGRAM...]             all of them, one line for each: user, owner, kind, name, programs, first place
//   modules summary [PROGRAM...]          what each module offers and uses, as the tables of docs/modules.md
//   modules plant COUNT SEED [PROGRAM...] plants forbidden and allowed uses in the real files, in memory, and checks that
//                                         the first are found and nothing else is
//   modules oracle COUNT SEED [PROGRAM...] renames definitions, in memory, and compares clang's errors with the uses: COUNT of
//                                         each kind in a program, or each once if there are no more
//   modules raw [PROGRAM...]              all of it for a script, such as `restructure account`: a line for each definition
//                                         and declaration (program, file, lines, the name's line, kind, what it gives,
//                                         linkage, name), and one for each use
//   modules --self-test DIR               the same rules on a small program (src/tests/tools/ci/modules), one planted case after another
//
//   --table FILE   another table than src/buster/tools/ci/modules.txt
//   --builds FILE  more programs, such as src/buster/tools/ci/modules-builds.txt with the sanitizer builds: lines `program`
//   --root DIR     another tree than the working directory
//   --as-is        as if no definition moved: the lines `moves` don't count
//   CLANG          in the environment: another clang than PATH's, for its own headers
//
// It parses each program with clang's C library and that program's flags, so it sees what clang sees: the syntax tree has
// every use of a function, type, field, enumerator, table and variable, whichever header made it visible. The preprocessor's
// record has the macros, but not those that a macro's own text expands, and not one that is handed to another by its name. So
// these texts are read too: each macro that they name counts, for a macro's own text whether anybody expands it or not. A name
// that is made with ## has no place of its own and counts for the file that expands it. If it is a macro, nothing reports it:
// then every macro that fits the fixed part of the text counts as used.
//
// A definition belongs to the module of its file, or to the one that a `moves` line of the table names: so the table says
// where it shall go before it moves. An enumerator or a field goes with its type, but for the fields of the big shared
// structures, whose modules the `owner` lines name. The user of a name is the definition whose text has the name in it: the
// text of a macro or of an inline function is its own, not that of who expands or calls it. A structure behind a pointer needs
// its name alone, which any file can declare for itself: inside an area that is no use, between areas it is one.
//
// Exit status: 0 as allowed, 1 something isn't, 2 a wrong command, table or program.
//
// Layout: Table (modules_table.h: its lines); Walk (one program, in a process of its own, writes its uses to a file); Uses (all programs'
// together, sorted); the judge; plant and oracle, which parse again with changed files in memory; the self-test; main. It
// is CI tooling outside the compile path and has no vector path.

#define _GNU_SOURCE
#include <clang-c/Index.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include "modules_table.h"

static FILE* modules_out;                       // where the judge writes
static struct CXUnsavedFile* modules_memory;    // files whose text is in memory, for the self-test
static uint32_t modules_memory_count;
// Faults of the walk, for the self-test alone: a kind whose uses it leaves out, and one of whose uses it invents more, at the
// first line of the table's first file.
static uint32_t modules_blind = BUSTER_MODULES_NONE;
static uint32_t modules_invents = BUSTER_MODULES_NONE;
static bool modules_last_alone; // of a macro's definitions that a macro's text can mean, the walk takes only the last one

// What an item gives its program. Two that differ only in this have one name, one file and the same lines, as a function's body
// and a prototype in its place.
typedef enum ModulesGives
{
    MODULES_GIVES_BODY,        // of a function, a structure or an enumeration
    MODULES_GIVES_PROTOTYPE,   // a function's
    MODULES_GIVES_NAME,        // of a type alone
    MODULES_GIVES_TYPEDEF,
    MODULES_GIVES_INITIALIZED, // an object, with a value
    MODULES_GIVES_TENTATIVE,   // an object that has none. Several of these are one object
    MODULES_GIVES_EXTERN,      // an object's declaration
    MODULES_GIVES_TEXT,        // a macro's
    MODULES_GIVES_INSIDE,      // a macro in the middle of another definition
    MODULES_GIVES_ASSERTION,
    MODULES_GIVES,
} ModulesGives;

static const char* const modules_gives[MODULES_GIVES] = { "body", "prototype", "name", "typedef", "initialized", "tentative", "extern", "text", "inside", "assertion" };

// The table with the lines of another file behind it: programs that only some proofs need.
static ModulesTable modules_table_with(const char* path, const char* builds)
{
    char* text = modules_read(path);
    if (builds != NULL)
    {
        char* const more = modules_read(builds);
        const size_t length = strlen(text) + strlen(more) + 2u;
        char* const both = malloc(length);
        if (both == NULL)
        {
            modules_die("out of memory");
        }
        snprintf(both, length, "%s\n%s", text, more);
        text = both;
    }
    return modules_table_text(path, text);
}

// Whether TEXT is what PATTERN names: itself, or with a * in it, a beginning and an end.
static bool modules_fits(const char* pattern, const char* text)
{
    const char* const star = strchr(pattern, '*');
    const size_t length = strlen(text);
    const size_t before = star != NULL ? (size_t)(star - pattern) : 0u;
    const size_t after = star != NULL ? strlen(star + 1) : 0u;
    return star == NULL ? strcmp(pattern, text) == 0
                        : length >= before + after && memcmp(text, pattern, before) == 0 && memcmp(text + length - after, star + 1, after) == 0;
}

// The module of a field, or of a definition in FILE, by the table's lines, or BUSTER_MODULES_NONE if none names it. The last
// line that fits counts, and only it is of use.
static uint32_t modules_given(const ModulesTable* table, uint32_t file, const char* name)
{
    uint32_t last = BUSTER_MODULES_NONE;
    for (uint32_t i = 0u; i < table->owner_count; i += 1u)
    {
        const ModulesOwner* const owner = &table->owners[i];
        last = owner->file == file && (file == BUSTER_MODULES_NONE || !table->as_is) && modules_fits(owner->pattern, name) ? i : last;
    }
    if (last != BUSTER_MODULES_NONE)
    {
        table->owners[last].used = true;
    }
    return last != BUSTER_MODULES_NONE ? table->owners[last].module : BUSTER_MODULES_NONE;
}

// ---------------------------------------------------------------------------
// One program
// ---------------------------------------------------------------------------

// What a cursor refers to, kept by the declaration's address.
typedef struct ModulesTarget ModulesTarget;
struct ModulesTarget
{
    const void* key;
    char* name;    // null for nothing that counts
    uint32_t file; // of the table
    uint32_t line;
    ModulesKind kind;
    const char* call; // the table's name for a function that reaches the system
};

typedef struct ModulesMacro ModulesMacro;
struct ModulesMacro
{
    char* name;
    uint32_t file;
    uint32_t line;
    uint32_t order; // in the preprocessor's record, which goes through the program as clang reads it
};

// A definition or declaration at a file's top level, with the lines that it takes: what a use stands in.
typedef struct ModulesItem ModulesItem;
struct ModulesItem
{
    char* name;
    uint32_t file;
    uint32_t first;
    uint32_t last;
    uint32_t place; // the line of its name, 0 for an assertion behind it
    uint32_t order; // in the program's text, among all but macros
    ModulesKind kind;
    ModulesGives gives;
    bool external;  // another object could use it
    bool inside;    // a macro in the middle of another definition, which it goes with
};

// How a name is used, where that counts.
typedef enum ModulesHow
{
    MODULES_NAMES,
    MODULES_WRITES, // a field: gives it or what it points to another value, or hands its address to something that can
    MODULES_POINTS, // a structure: a declaration or a cast has it behind a pointer
} ModulesHow;

typedef struct ModulesRef ModulesRef;
struct ModulesRef
{
    const char* name;
    uint32_t file; // where the use stands
    uint32_t line;
    uint32_t target; // the file of the definition
    uint32_t target_line;
    ModulesKind kind;
    ModulesHow how;
};

// A word that a macro's text has, or that an expansion hands over: a macro's name, or with a * a pattern of names that ## makes.
typedef struct ModulesWord ModulesWord;
struct ModulesWord
{
    char* word;
    uint32_t file;
    uint32_t line;
    uint32_t order; // of the macro whose text has it, or of the expansion
    bool handed;    // by an expansion
    char* of;       // the macro whose text has it, or that is expanded
};

typedef struct ModulesWalk ModulesWalk;
struct ModulesWalk
{
    const ModulesTable* table;
    CXTranslationUnit unit;
    FILE* out;
    const char* root;
    size_t root_length;
    ModulesTarget* targets; // open addressing
    uint32_t target_mask;
    uint32_t target_count;
    const void* last_file; // the last one asked for, and
    uint32_t last_place;   // its place in the table
    bool* included;        // for each file of the table: whether this program has it
    char** strangers;          // files of the tree that the table doesn't have
    uint32_t stranger_count;
    uint32_t stranger_capacity;
    uint32_t order; // how many definitions and expansions of macros it has seen
    ModulesMacro* macros;
    uint32_t macro_count;
    uint32_t macro_capacity;
    ModulesMacro* expansions; // of the macros of the table's files, outside of other expansions
    uint32_t expansion_count;
    uint32_t expansion_capacity;
    ModulesWord* words;
    uint32_t word_count;
    uint32_t word_capacity;
    ModulesItem* items;
    uint32_t item_count;
    uint32_t item_capacity;
    ModulesRef* members; // where each field and each enumerator is defined
    uint32_t member_count;
    uint32_t member_capacity;
    ModulesRef* refs;
    uint32_t ref_count;
    uint32_t ref_capacity;
    ModulesRef* calls; // that reach the system
    uint32_t call_count;
    uint32_t call_capacity;
    const void** written; // the uses of fields that write, by clang's addresses: a hash table
    uint32_t written_count;
    uint32_t written_mask;
};

static char* modules_string(CXString string)
{
    const char* const text = clang_getCString(string);
    char* const copy = strdup(text != NULL ? text : "");
    clang_disposeString(string);
    return copy;
}

// A name as one word. Clang describes a type without a name by its place, which every edit moves.
static char* modules_word(char* name)
{
    char* word = name;
    if (name[0] == '\0' || strpbrk(name, " \t(") != NULL)
    {
        free(name);
        word = strdup("unnamed");
    }
    return word;
}

// The path of a file under the root as the table writes it, or null.
static char* modules_path(const ModulesWalk* walk, CXFile file)
{
    char* const name = modules_string(clang_getFileName(file));
    const char* path = name;
    if (strncmp(path, walk->root, walk->root_length) == 0 && path[walk->root_length] == '/')
    {
        path += walk->root_length + 1u;
    }
    while (strncmp(path, "./", 2u) == 0)
    {
        path += 2;
    }
    char* const result = path[0] != '/' && path[0] != '\0' ? realpath(path, NULL) : NULL;
    char* inside = NULL;
    if (result != NULL && strncmp(result, walk->root, walk->root_length) == 0)
    {
        inside = strdup(result + walk->root_length + 1u);
    }
    else if (path[0] != '/' && path[0] != '\0')
    {
        inside = strdup(path); // a file in memory alone
    }
    free(result);
    free(name);
    return inside;
}

// The table's place of a file, or BUSTER_MODULES_NONE.
static uint32_t modules_file(ModulesWalk* walk, CXFile file)
{
    if (file != NULL && file != walk->last_file)
    {
        char* const path = modules_path(walk, file);
        walk->last_place = path != NULL ? modules_find_file(walk->table, path) : BUSTER_MODULES_NONE;
        walk->last_file = file;
        bool known = path == NULL || walk->last_place != BUSTER_MODULES_NONE;
        for (uint32_t i = 0u; !known && i < walk->stranger_count; i += 1u)
        {
            known = strcmp(walk->strangers[i], path) == 0;
        }
        if (known)
        {
            free(path);
        }
        else
        {
            walk->strangers = modules_grow(walk->strangers, &walk->stranger_capacity, walk->stranger_count + 1u, sizeof(char*));
            walk->strangers[walk->stranger_count] = path;
            walk->stranger_count += 1u;
        }
    }
    return file != NULL ? walk->last_place : BUSTER_MODULES_NONE;
}

// Each file of the program, also one that holds nothing but conditions.
static void modules_included(CXFile file, CXSourceLocation* stack, unsigned depth, CXClientData data)
{
    (void)stack;
    (void)depth;
    ModulesWalk* const walk = data;
    const uint32_t place = modules_file(walk, file);
    if (place != BUSTER_MODULES_NONE)
    {
        walk->included[place] = true;
    }
}

// Where a cursor's text stands: in the text of a macro for a name in it, and for a name that ## made, which has no file of
// its own, where the macro is expanded.
static uint32_t modules_place(ModulesWalk* walk, CXCursor cursor, unsigned* line)
{
    CXFile file = NULL;
    const CXSourceLocation location = clang_getCursorLocation(cursor);
    clang_getSpellingLocation(location, &file, line, NULL, NULL);
    if (file == NULL)
    {
        clang_getExpansionLocation(location, &file, line, NULL, NULL);
    }
    return modules_file(walk, file);
}

// The name of the structure that has a field, past those without a name.
static char* modules_record(CXCursor field)
{
    CXCursor record = clang_getCursorSemanticParent(field);
    while (clang_Cursor_isAnonymous(record) || clang_Cursor_isAnonymousRecordDecl(record))
    {
        record = clang_getCursorSemanticParent(record);
    }
    char* name = modules_string(clang_getCursorSpelling(record));
    if (name[0] == '\0' || strchr(name, '(') != NULL)
    {
        // `typedef struct { ... } Name;`
        free(name);
        name = modules_word(modules_string(clang_getTypeSpelling(clang_getCursorType(record))));
    }
    return name;
}

static ModulesTarget modules_target(ModulesWalk* walk, CXCursor referenced)
{
    ModulesTarget target = { .file = BUSTER_MODULES_NONE };
    CXCursor definition = referenced;
    bool counts = true;
    switch (clang_getCursorKind(referenced))
    {
        case CXCursor_FunctionDecl:
            definition = clang_getCursorDefinition(referenced);
            target.kind = !clang_Cursor_isNull(definition) && clang_Cursor_isFunctionInlined(definition) ? MODULES_INLINE : MODULES_FUNCTION;
            break;
        case CXCursor_VarDecl:
            definition = clang_getCursorDefinition(referenced);
            target.kind = MODULES_TABLE;
            counts = clang_getCursorLinkage(referenced) != CXLinkage_NoLinkage;
            break;
        case CXCursor_TypedefDecl:
        {
            // A structure's own name belongs to where the structure stands, not to an earlier typedef of it.
            const CXCursor type = clang_getTypeDeclaration(clang_getTypedefDeclUnderlyingType(referenced));
            const CXCursor body = clang_getCursorDefinition(type);
            char* const alias = modules_string(clang_getCursorSpelling(referenced));
            char* const tag = modules_string(clang_getCursorSpelling(type));
            definition = !clang_Cursor_isNull(body) && strcmp(alias, tag) == 0 ? body : referenced;
            free(alias);
            free(tag);
            target.kind = MODULES_TYPE;
            break;
        }
        case CXCursor_StructDecl:
        case CXCursor_UnionDecl:
        case CXCursor_EnumDecl:
            definition = clang_getCursorDefinition(referenced);
            target.kind = MODULES_TYPE;
            break;
        case CXCursor_EnumConstantDecl:
            target.kind = MODULES_ENUMERATOR;
            break;
        case CXCursor_FieldDecl:
            target.kind = MODULES_FIELD;
            break;
        case CXCursor_MacroDefinition:
            target.kind = MODULES_MACRO;
            break;
        default:
            counts = false;
            break;
    }
    if (counts)
    {
        unsigned line = 0u;
        target.file = modules_place(walk, clang_Cursor_isNull(definition) ? referenced : definition, &line);
        target.line = line;
    }
    // One that this program has no body of, whoever declares it.
    if (target.kind == MODULES_FUNCTION && counts && clang_Cursor_isNull(definition))
    {
        char* const name = modules_string(clang_getCursorSpelling(referenced));
        for (uint32_t i = 0u; target.call == NULL && i < walk->table->call_count; i += 1u)
        {
            target.call = strcmp(walk->table->calls[i], name) == 0 ? walk->table->calls[i] : NULL;
        }
        free(name);
    }
    if (target.file != BUSTER_MODULES_NONE && walk->table->files[target.file].module != BUSTER_MODULES_NONE)
    {
        char* const name = modules_string(clang_getCursorSpelling(referenced));
        if (target.kind == MODULES_FIELD && (name[0] == '\0' || strchr(name, '(') != NULL))
        {
            free(name); // a union or structure without a name: what it holds counts as the outer one's
        }
        else if (target.kind == MODULES_FIELD)
        {
            char* const record = modules_record(referenced);
            target.name = modules_text("%s.%s", record, name);
            free(record);
            free(name);
        }
        else if (strncmp(name, "__builtin_", 10u) == 0 || name[0] == '\0')
        {
            free(name); // clang puts its own functions where they are first used
        }
        else
        {
            target.name = modules_word(name);
        }
    }
    return target;
}

static const ModulesTarget* modules_known(ModulesWalk* walk, CXCursor referenced)
{
    // A declaration's address is its first datum, a macro's the only one that differs.
    const void* const key = referenced.data[0];
    uint32_t at = (uint32_t)(((uintptr_t)key >> 3) * 2654435761u) & walk->target_mask;
    while (walk->targets[at].key != NULL && walk->targets[at].key != key)
    {
        at = (at + 1u) & walk->target_mask;
    }
    if (walk->targets[at].key == NULL)
    {
        walk->targets[at] = modules_target(walk, referenced);
        walk->targets[at].key = key;
        walk->target_count += 1u;
        if (2u * walk->target_count > walk->target_mask)
        {
            modules_die("too many names");
        }
    }
    return &walk->targets[at];
}

// Clang's address of an expression, which its cursor has second.
static const void* modules_expression(CXCursor cursor)
{
    return cursor.data[1];
}

// Where an expression's address stands in the table of those that write, or the free place for it.
static uint32_t modules_written_at(const ModulesWalk* walk, const void* key)
{
    uint32_t at = (uint32_t)(((uintptr_t)key >> 3) * 2654435761u) & walk->written_mask;
    while (walk->written[at] != NULL && walk->written[at] != key)
    {
        at = (at + 1u) & walk->written_mask;
    }
    return at;
}

static void modules_write_mark(ModulesWalk* walk, CXCursor field)
{
    if (walk->written == NULL || (walk->written_count + 1u) * 2u > walk->written_mask)
    {
        const void** const old = walk->written;
        const uint32_t old_count = old != NULL ? walk->written_mask + 1u : 0u;
        walk->written_mask = old != NULL ? walk->written_mask * 2u + 1u : 0xffffu;
        walk->written = calloc((size_t)walk->written_mask + 1u, sizeof(void*));
        if (walk->written == NULL)
        {
            modules_die("out of memory");
        }
        for (uint32_t i = 0u; i < old_count; i += 1u)
        {
            if (old[i] != NULL)
            {
                walk->written[modules_written_at(walk, old[i])] = old[i];
            }
        }
        free(old);
    }
    const uint32_t at = modules_written_at(walk, modules_expression(field));
    walk->written_count += walk->written[at] == NULL ? 1u : 0u;
    walk->written[at] = modules_expression(field);
}

typedef struct ModulesChild ModulesChild;
struct ModulesChild
{
    CXCursor cursor;
    uint32_t left;
    uint32_t count;
};

static enum CXChildVisitResult modules_child_visit(CXCursor cursor, CXCursor parent, CXClientData data)
{
    ModulesChild* const child = data;
    (void)parent;
    child->cursor = cursor;
    child->count += 1u;
    return child->count > child->left ? CXChildVisit_Break : CXChildVisit_Continue;
}

// A cursor's child by its number, or the null cursor. The number BUSTER_MODULES_NONE is the last one's.
static CXCursor modules_child(CXCursor cursor, uint32_t number)
{
    ModulesChild child = { .cursor = clang_getNullCursor(), .left = number };
    clang_visitChildren(cursor, modules_child_visit, &child);
    return child.count > number || number == BUSTER_MODULES_NONE ? child.cursor : clang_getNullCursor();
}

static bool modules_is_pointer(CXCursor expression)
{
    return clang_getCanonicalType(clang_getCursorType(expression)).kind == CXType_Pointer;
}

static bool modules_is_address(CXCursor expression)
{
    return clang_getCursorKind(expression) == CXCursor_UnaryOperator && clang_getCursorUnaryOperatorKind(expression) == CXUnaryOperator_AddrOf;
}

// An expression without the brackets and the implicit conversions around it.
static CXCursor modules_bare(CXCursor expression)
{
    CXCursor at = expression;
    CXCursor inner = at;
    while (!clang_Cursor_isNull(inner))
    {
        at = inner;
        const enum CXCursorKind kind = clang_getCursorKind(at);
        inner = kind == CXCursor_ParenExpr || kind == CXCursor_UnexposedExpr ? modules_child(at, 0u) : clang_getNullCursor();
    }
    return at;
}

// Marks the field that EXPRESSION is, and those that it is a part of or behind: what `EXPRESSION = 0` changes, or for a pointer
// `*EXPRESSION = 0`. For `a->b.c[i]` these are c and b. A `->` ends it, since another structure begins there, but for one behind
// an & or an array, which stays in the same one.
static void modules_marks(ModulesWalk* walk, CXCursor expression)
{
    CXCursor at = expression;
    while (!clang_Cursor_isNull(at))
    {
        const enum CXCursorKind kind = clang_getCursorKind(at);
        const enum CXUnaryOperatorKind unary = kind == CXCursor_UnaryOperator ? clang_getCursorUnaryOperatorKind(at) : CXUnaryOperator_Invalid;
        CXCursor next = clang_getNullCursor();
        if (kind == CXCursor_MemberRefExpr)
        {
            const CXCursor inner = modules_child(at, 0u);
            const CXCursor bare = modules_bare(inner);
            const enum CXTypeKind type = clang_getCanonicalType(clang_getCursorType(bare)).kind;
            modules_write_mark(walk, at);
            next = !clang_Cursor_isNull(inner) && (!modules_is_pointer(inner) || modules_is_address(bare) || type == CXType_ConstantArray || type == CXType_IncompleteArray) ? bare : next;
        }
        else if (kind == CXCursor_ParenExpr || kind == CXCursor_UnexposedExpr || kind == CXCursor_ArraySubscriptExpr || unary == CXUnaryOperator_Deref || unary == CXUnaryOperator_AddrOf)
        {
            next = modules_child(at, 0u);
        }
        else if (kind == CXCursor_CStyleCastExpr)
        {
            next = modules_child(at, BUSTER_MODULES_NONE); // the names in its type stand before the value
        }
        else if (kind == CXCursor_ConditionalOperator)
        {
            modules_marks(walk, modules_child(at, 1u));
            next = modules_child(at, 2u);
        }
        else if (kind == CXCursor_BinaryOperator && modules_is_pointer(at))
        {
            // `p + n` and `n + p` are places behind p, and `a, p` is p.
            const CXCursor first = modules_child(at, 0u);
            next = clang_getCursorBinaryOperatorKind(at) != CXBinaryOperator_Comma && modules_is_pointer(first) ? first : modules_child(at, 1u);
        }
        at = next;
    }
}

// Marks what a pointer lets its receiver write, if it points to something that isn't const.
static void modules_hands_out(ModulesWalk* walk, CXCursor expression)
{
    const CXType type = clang_getCanonicalType(clang_getCursorType(expression));
    if (type.kind == CXType_Pointer && !clang_isConstQualifiedType(clang_getPointeeType(type)))
    {
        modules_marks(walk, expression);
    }
}

// Whether an operation of clang's __atomic functions, which has no kind of its own, only loads.
static bool modules_loads(ModulesWalk* walk, CXCursor atomic)
{
    CXToken* const token = clang_getToken(walk->unit, clang_getCursorLocation(atomic));
    char* const name = token != NULL ? modules_string(clang_getTokenSpelling(walk->unit, *token)) : strdup("");
    const bool loads = strcasestr(name, "load") != NULL;
    free(name);
    if (token != NULL)
    {
        clang_disposeTokens(walk->unit, token, 1u);
    }
    return loads;
}

// Marks the fields that a statement, an expression or an initialized variable writes, or hands to something that can.
static void modules_writes(ModulesWalk* walk, CXCursor cursor, enum CXCursorKind kind, enum CXCursorKind parent)
{
    if (parent == CXCursor_InitListExpr)
    {
        modules_hands_out(walk, cursor);
    }
    if (kind == CXCursor_BinaryOperator || kind == CXCursor_CompoundAssignOperator)
    {
        const enum CXBinaryOperatorKind operator = clang_getCursorBinaryOperatorKind(cursor);
        if (operator >= CXBinaryOperator_Assign && operator <= CXBinaryOperator_OrAssign)
        {
            modules_marks(walk, modules_child(cursor, 0u));
            modules_hands_out(walk, modules_child(cursor, 1u));
        }
    }
    else if (kind == CXCursor_UnaryOperator)
    {
        const enum CXUnaryOperatorKind operator = clang_getCursorUnaryOperatorKind(cursor);
        if (operator == CXUnaryOperator_PostInc || operator == CXUnaryOperator_PostDec || operator == CXUnaryOperator_PreInc || operator == CXUnaryOperator_PreDec)
        {
            modules_marks(walk, modules_child(cursor, 0u));
        }
    }
    else if (kind == CXCursor_VarDecl)
    {
        const CXCursor value = clang_Cursor_getVarDeclInitializer(cursor);
        if (!clang_Cursor_isNull(value))
        {
            modules_hands_out(walk, value);
        }
    }
    else if (kind == CXCursor_CallExpr)
    {
        const int count = clang_Cursor_getNumArguments(cursor);
        for (int i = 0; i < count; i += 1)
        {
            modules_hands_out(walk, clang_Cursor_getArgument(cursor, (unsigned)i));
        }
    }
    else if (kind == CXCursor_ReturnStmt)
    {
        modules_hands_out(walk, modules_child(cursor, 0u));
    }
    else if (kind == CXCursor_UnexposedExpr)
    {
        // More than one child has `.field = value` in an initializer, and an atomic operation, whose first is the place.
        const CXCursor first = modules_child(cursor, 0u);
        const CXCursor second = modules_child(cursor, 1u);
        if (!clang_Cursor_isNull(second) && clang_getCursorKind(first) == CXCursor_MemberRef)
        {
            modules_hands_out(walk, modules_child(cursor, BUSTER_MODULES_NONE));
        }
        else if (!clang_Cursor_isNull(second) && (!clang_Cursor_isNull(modules_child(cursor, 2u)) || !modules_loads(walk, cursor)))
        {
            modules_hands_out(walk, first);
        }
    }
}

static void modules_note(ModulesWalk* walk, uint32_t user, uint32_t line, ModulesKind kind, const char* name, uint32_t file, uint32_t target_line, ModulesHow how)
{
    const uint32_t count = (uint32_t)kind == modules_blind ? 0u : (uint32_t)kind == modules_invents ? 2u : 1u;
    walk->refs = modules_grow(walk->refs, &walk->ref_capacity, walk->ref_count + 2u, sizeof(ModulesRef));
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        walk->refs[walk->ref_count] = (ModulesRef){ .name = name, .file = i == 0u ? user : 0u, .line = i == 0u ? line : 1u, .target = file, .target_line = target_line, .kind = kind, .how = how };
        walk->ref_count += 1u;
    }
}

static void modules_item(ModulesWalk* walk, char* name, ModulesKind kind, ModulesGives gives, bool external, uint32_t file, uint32_t first, uint32_t last, uint32_t place)
{
    walk->items = modules_grow(walk->items, &walk->item_capacity, walk->item_count + 1u, sizeof(ModulesItem));
    walk->items[walk->item_count] =
        (ModulesItem){ .name = name, .file = file, .first = first, .last = last < first ? first : last, .place = place, .order = walk->item_count, .kind = kind, .gives = gives, .external = external };
    walk->item_count += 1u;
}

static uint32_t modules_last_line(CXCursor cursor)
{
    unsigned line = 0u;
    clang_getExpansionLocation(clang_getRangeEnd(clang_getCursorExtent(cursor)), NULL, &line, NULL, NULL);
    return line;
}

static uint32_t modules_first_line(CXCursor cursor)
{
    unsigned line = 0u;
    clang_getExpansionLocation(clang_getRangeStart(clang_getCursorExtent(cursor)), NULL, &line, NULL, NULL);
    return line;
}

// What an assertion holds for, and goes with: the definition before it, or a macro between the two that it names. Clang visits
// all macros and their uses first, so they are known.
static uint32_t modules_asserted(const ModulesWalk* walk, uint32_t file, uint32_t first, uint32_t last)
{
    const uint32_t newest = walk->item_count - 1u;
    uint32_t found = walk->item_count != 0u && walk->items[newest].file == file && walk->items[newest].kind != MODULES_MACRO ? newest : BUSTER_MODULES_NONE;
    for (uint32_t r = 0u; r < walk->ref_count; r += 1u)
    {
        const ModulesRef* const ref = &walk->refs[r];
        const bool named = ref->kind == MODULES_MACRO && ref->file == file && ref->line >= first && ref->line <= last && ref->target == file && ref->target_line < first;
        for (uint32_t i = 0u; named && i < walk->item_count; i += 1u)
        {
            const ModulesItem* const item = &walk->items[i];
            const bool macro = item->kind == MODULES_MACRO && item->file == file && item->place == ref->target_line;
            found = macro && (found == BUSTER_MODULES_NONE || item->first > walk->items[found].last) ? i : found;
        }
    }
    return found;
}

// What a declaration at the top level gives. clang's own `is a definition` says no to a tentative one, as to `extern`.
static ModulesGives modules_given_by(CXCursor cursor, enum CXCursorKind kind)
{
    const bool defines = clang_isCursorDefinition(cursor) != 0u;
    ModulesGives gives = MODULES_GIVES_TYPEDEF;
    if (kind == CXCursor_StaticAssert)
    {
        gives = MODULES_GIVES_ASSERTION;
    }
    else if (kind == CXCursor_FunctionDecl)
    {
        gives = defines ? MODULES_GIVES_BODY : MODULES_GIVES_PROTOTYPE;
    }
    else if (kind == CXCursor_VarDecl)
    {
        const bool valued = !clang_Cursor_isNull(clang_Cursor_getVarDeclInitializer(cursor));
        gives = valued ? MODULES_GIVES_INITIALIZED : clang_Cursor_getStorageClass(cursor) == CX_SC_Extern ? MODULES_GIVES_EXTERN : MODULES_GIVES_TENTATIVE;
    }
    else if (kind != CXCursor_TypedefDecl)
    {
        gives = defines ? MODULES_GIVES_BODY : MODULES_GIVES_NAME;
    }
    return gives;
}

static enum CXChildVisitResult modules_first_constant(CXCursor cursor, CXCursor parent, CXClientData data)
{
    (void)parent;
    const bool found = clang_getCursorKind(cursor) == CXCursor_EnumConstantDecl;
    if (found)
    {
        *(CXCursor*)data = cursor;
    }
    return found ? CXChildVisit_Break : CXChildVisit_Continue;
}

// The name of a declaration at the top level. An enumeration without one goes by its first constant, as restructure.c has it.
static char* modules_top_name(CXCursor cursor, enum CXCursorKind kind)
{
    char* name = modules_word(modules_string(clang_getCursorSpelling(cursor)));
    if (kind == CXCursor_EnumDecl && strcmp(name, "unnamed") == 0)
    {
        CXCursor constant = clang_getNullCursor();
        clang_visitChildren(cursor, modules_first_constant, &constant);
        free(name);
        name = modules_word(modules_string(clang_getCursorSpelling(constant)));
    }
    return name;
}

// Keeps a declaration at the top level as an item.
static void modules_top(ModulesWalk* walk, CXCursor cursor, enum CXCursorKind cursor_kind)
{
    unsigned line = 0u;
    const uint32_t file = modules_place(walk, cursor, &line);
    const bool record = cursor_kind == CXCursor_StructDecl || cursor_kind == CXCursor_UnionDecl || cursor_kind == CXCursor_EnumDecl;
    const bool function = cursor_kind == CXCursor_FunctionDecl;
    const uint32_t first = modules_first_line(cursor);
    const uint32_t last = modules_last_line(cursor);
    const uint32_t asserted = cursor_kind == CXCursor_StaticAssert && file != BUSTER_MODULES_NONE ? modules_asserted(walk, file, first, last) : BUSTER_MODULES_NONE;
    if (asserted != BUSTER_MODULES_NONE)
    {
        modules_item(walk, strdup(walk->items[asserted].name), walk->items[asserted].kind, MODULES_GIVES_ASSERTION, false, file, first, last, 0u); // another piece of the same name
    }
    else if (cursor_kind == CXCursor_StaticAssert && file != BUSTER_MODULES_NONE)
    {
        modules_item(walk, strdup("unnamed"), MODULES_TYPE, MODULES_GIVES_ASSERTION, false, file, first, last, 0u); // in front of everything that it could go with
    }
    else if (file != BUSTER_MODULES_NONE && (record || function || cursor_kind == CXCursor_VarDecl || cursor_kind == CXCursor_TypedefDecl))
    {
        const CXCursor definition = clang_getCursorDefinition(cursor);
        const bool inlined = function && clang_Cursor_isFunctionInlined(clang_Cursor_isNull(definition) ? cursor : definition);
        const ModulesKind kind = inlined ? MODULES_INLINE : function ? MODULES_FUNCTION : cursor_kind == CXCursor_VarDecl ? MODULES_TABLE : MODULES_TYPE;
        const bool external = (function || cursor_kind == CXCursor_VarDecl) && clang_getCursorLinkage(cursor) == CXLinkage_External;
        modules_item(walk, modules_top_name(cursor, cursor_kind), kind, modules_given_by(cursor, cursor_kind), external, file, first, last, line);
    }
}

// Whether token I of a macro's definition begins a name that ## makes, and the pattern of all of them: each parameter in it
// is a *. A pattern of nothing but parameters is a lone *.
static uint32_t modules_pasted(char* const* tokens, uint32_t count, uint32_t i, uint32_t parameters_end, char* pattern, size_t room)
{
    uint32_t end = i;
    size_t length = 0u;
    bool star = false;
    bool more = i + 1u < count && strcmp(tokens[i + 1u], "##") == 0;
    while (more)
    {
        bool parameter = false;
        for (uint32_t p = 1u; p < parameters_end; p += 1u)
        {
            parameter = parameter || strcmp(tokens[p], tokens[end]) == 0;
        }
        const char* const piece = parameter ? (star ? "" : "*") : tokens[end];
        const size_t bytes = strlen(piece);
        star = parameter;
        if (length + bytes + 1u < room)
        {
            memcpy(pattern + length, piece, bytes + 1u);
            length += bytes;
        }
        more = end + 2u < count && strcmp(tokens[end + 1u], "##") == 0;
        end += more ? 2u : 1u;
    }
    return end;
}

// Keeps a macro's name and every word of its text that can be another macro's.
static void modules_macro_text(ModulesWalk* walk, CXCursor cursor, uint32_t file, uint32_t line)
{
    CXToken* raw = NULL;
    unsigned count = 0u;
    clang_tokenize(walk->unit, clang_getCursorExtent(cursor), &raw, &count);
    char** const tokens = calloc(count + 1u, sizeof(char*));
    CXTokenKind* const kinds = calloc(count + 1u, sizeof(CXTokenKind));
    for (unsigned i = 0u; i < count; i += 1u)
    {
        tokens[i] = modules_string(clang_getTokenSpelling(walk->unit, raw[i]));
        kinds[i] = clang_getTokenKind(raw[i]);
    }
    // The parameters are the words up to the first ), if a ( stands right behind the name. clang_Cursor_isMacroFunctionLike says
    // no for a macro that is undefined later.
    uint32_t parameters_end = 1u;
    unsigned name_end = 0u;
    unsigned open = 1u;
    if (count > 1u && strcmp(tokens[1], "(") == 0)
    {
        clang_getSpellingLocation(clang_getRangeEnd(clang_getTokenExtent(walk->unit, raw[0])), NULL, NULL, NULL, &name_end);
        clang_getSpellingLocation(clang_getRangeStart(clang_getTokenExtent(walk->unit, raw[1])), NULL, NULL, NULL, &open);
    }
    if (open == name_end)
    {
        while (parameters_end < count && strcmp(tokens[parameters_end], ")") != 0)
        {
            parameters_end += 1u;
        }
    }
    walk->macros = modules_grow(walk->macros, &walk->macro_capacity, walk->macro_count + 1u, sizeof(ModulesMacro));
    walk->macros[walk->macro_count] = (ModulesMacro){ .name = strdup(count != 0u ? tokens[0] : ""), .file = file, .line = line, .order = walk->order };
    walk->macro_count += 1u;
    modules_item(walk, modules_word(strdup(count != 0u ? tokens[0] : "")), MODULES_MACRO, MODULES_GIVES_TEXT, false, file, line, modules_last_line(cursor), line);
    for (uint32_t i = parameters_end; i < count; i += 1u)
    {
        char pattern[512] = "";
        const uint32_t end = modules_pasted(tokens, count, i, parameters_end, pattern, sizeof(pattern));
        bool parameter = false;
        for (uint32_t p = 1u; p < parameters_end; p += 1u)
        {
            parameter = parameter || strcmp(tokens[p], tokens[i]) == 0;
        }
        const bool word = kinds[i] == CXToken_Identifier || kinds[i] == CXToken_Keyword;
        const char* const kept = end != i ? pattern : word && !parameter ? tokens[i] : NULL;
        if (kept != NULL)
        {
            unsigned own_line = line;
            clang_getSpellingLocation(clang_getTokenLocation(walk->unit, raw[i]), NULL, &own_line, NULL, NULL);
            walk->words = modules_grow(walk->words, &walk->word_capacity, walk->word_count + 1u, sizeof(ModulesWord));
            walk->words[walk->word_count] = (ModulesWord){ .word = strdup(kept), .file = file, .line = own_line, .order = walk->order, .of = strdup(tokens[0]) };
            walk->word_count += 1u;
        }
        i = end != i ? end : i;
    }
    for (unsigned i = 0u; i < count; i += 1u)
    {
        free(tokens[i]);
    }
    free(tokens);
    free(kinds);
    clang_disposeTokens(walk->unit, raw, count);
}

// The words between the brackets of a macro's expansion. One that is a macro too can be handed over by its name alone, as in
// LIST(ROW), and be expanded inside: then the preprocessor's record doesn't have it.
static void modules_handed_over(ModulesWalk* walk, CXCursor cursor)
{
    const CXSourceRange extent = clang_getCursorExtent(cursor);
    unsigned begin = 0u;
    unsigned end = 0u;
    clang_getSpellingLocation(clang_getRangeStart(extent), NULL, NULL, NULL, &begin);
    clang_getSpellingLocation(clang_getRangeEnd(extent), NULL, NULL, NULL, &end);
    char* const name = modules_string(clang_getCursorSpelling(cursor));
    if (end > begin + strlen(name))
    {
        CXToken* raw = NULL;
        unsigned count = 0u;
        clang_tokenize(walk->unit, extent, &raw, &count);
        for (unsigned i = 1u; i < count; i += 1u)
        {
            CXFile file = NULL;
            unsigned line = 0u;
            if (clang_getTokenKind(raw[i]) == CXToken_Identifier)
            {
                clang_getSpellingLocation(clang_getTokenLocation(walk->unit, raw[i]), &file, &line, NULL, NULL);
                const uint32_t place = modules_file(walk, file);
                if (place != BUSTER_MODULES_NONE)
                {
                    walk->words = modules_grow(walk->words, &walk->word_capacity, walk->word_count + 1u, sizeof(ModulesWord));
                    walk->words[walk->word_count] = (ModulesWord){ .word = modules_string(clang_getTokenSpelling(walk->unit, raw[i])), .file = place, .line = line, .order = walk->order, .handed = true, .of = strdup(name) };
                    walk->word_count += 1u;
                }
            }
        }
        clang_disposeTokens(walk->unit, raw, count);
    }
    free(name);
}

// Whether TYPE, or what it leads to by pointers, results and parameters, has RECORD as an array's element or as an atomic value.
// Both need the structure's definition, also behind a pointer: `Second (*rows)[2]`.
static bool modules_holds(CXType type, CXType record)
{
    const CXType element = type.kind == CXType_Atomic ? clang_Type_getValueType(type) : clang_getArrayElementType(type);
    const bool array = type.kind == CXType_ConstantArray || type.kind == CXType_IncompleteArray || type.kind == CXType_VariableArray;
    bool holds = false;
    if (array || type.kind == CXType_Atomic)
    {
        holds = clang_equalTypes(element, record) != 0 || modules_holds(element, record);
    }
    else if (type.kind == CXType_Pointer)
    {
        holds = modules_holds(clang_getPointeeType(type), record);
    }
    else if (type.kind == CXType_FunctionProto || type.kind == CXType_FunctionNoProto)
    {
        holds = modules_holds(clang_getResultType(type), record);
        for (int i = 0; !holds && i < clang_getNumArgTypes(type); i += 1)
        {
            holds = modules_holds(clang_getArgType(type, (unsigned)i), record);
        }
    }
    return holds;
}

// Whether a declaration is `typedef struct X X;` for the structure NAMED: the name, for a pointer to it.
static bool modules_declares_name(CXCursor declaration, CXCursor named)
{
    char* const alias = modules_string(clang_getCursorSpelling(declaration));
    char* const tag = modules_string(clang_getCursorSpelling(named));
    const bool same = clang_getCursorKind(declaration) == CXCursor_TypedefDecl && strcmp(alias, tag) == 0;
    free(alias);
    free(tag);
    return same && clang_getCanonicalType(clang_getTypedefDeclUnderlyingType(declaration)).kind == CXType_Record;
}

// Whether a declaration or a cast names a structure only behind a pointer. C needs its name alone for that, which any file can
// declare for itself, and nobody can do anything with such a pointer but hand it on.
static bool modules_points(CXCursor declaration, CXCursor named)
{
    const enum CXCursorKind kind = clang_getCursorKind(declaration);
    const CXType record = clang_getCanonicalType(clang_getCursorType(named));
    const bool declares = kind == CXCursor_FieldDecl || kind == CXCursor_VarDecl || kind == CXCursor_ParmDecl || kind == CXCursor_FunctionDecl || kind == CXCursor_CStyleCastExpr;
    CXType type = clang_getCanonicalType(kind == CXCursor_FunctionDecl ? clang_getCursorResultType(declaration) : clang_getCursorType(declaration));
    while (type.kind == CXType_ConstantArray || type.kind == CXType_IncompleteArray || type.kind == CXType_VariableArray)
    {
        type = clang_getArrayElementType(type);
    }
    return (declares && record.kind == CXType_Record && type.kind == CXType_Pointer && !modules_holds(type, record)) || modules_declares_name(declaration, named);
}

// The instruction that enters the kernel, where a table's line `past` or a message names it.
#define BUSTER_MODULES_INSTRUCTION "the-instruction-syscall"

static bool modules_enters(const ModulesWalk* walk, CXCursor assembly)
{
    CXToken* tokens = NULL;
    unsigned count = 0u;
    bool enters = false;
    clang_tokenize(walk->unit, clang_getCursorExtent(assembly), &tokens, &count);
    for (unsigned i = 0u; !enters && i < count; i += 1u)
    {
        char* const token = modules_string(clang_getTokenSpelling(walk->unit, tokens[i]));
        enters = token[0] == '"' && (strstr(token, "syscall") != NULL || strstr(token, "sysenter") != NULL || strstr(token, "int $0x80") != NULL);
        free(token);
    }
    clang_disposeTokens(walk->unit, tokens, count);
    return enters;
}

static void modules_call(ModulesWalk* walk, CXCursor cursor, const char* name)
{
    unsigned line = 0u;
    const uint32_t user = modules_place(walk, cursor, &line);
    if (user != BUSTER_MODULES_NONE)
    {
        walk->calls = modules_grow(walk->calls, &walk->call_capacity, walk->call_count + 1u, sizeof(ModulesRef));
        walk->calls[walk->call_count] = (ModulesRef){ .name = name, .file = user, .line = line };
        walk->call_count += 1u;
    }
}

static enum CXChildVisitResult modules_visit(CXCursor cursor, CXCursor parent, CXClientData data)
{
    ModulesWalk* const walk = data;
    const enum CXCursorKind kind = clang_getCursorKind(cursor);
    unsigned line = 0u;
    if (clang_getCursorKind(parent) == CXCursor_TranslationUnit && kind != CXCursor_MacroDefinition)
    {
        modules_top(walk, cursor, kind);
    }
    modules_writes(walk, cursor, kind, clang_getCursorKind(parent));
    walk->order += kind == CXCursor_MacroDefinition || kind == CXCursor_MacroExpansion ? 1u : 0u;
    if (kind == CXCursor_MacroDefinition)
    {
        const uint32_t file = modules_place(walk, cursor, &line);
        if (file != BUSTER_MODULES_NONE)
        {
            modules_macro_text(walk, cursor, file, line);
        }
    }
    else if (kind == CXCursor_FieldDecl || kind == CXCursor_EnumConstantDecl)
    {
        const ModulesTarget* const target = modules_known(walk, cursor);
        if (target->name != NULL)
        {
            walk->members = modules_grow(walk->members, &walk->member_capacity, walk->member_count + 1u, sizeof(ModulesRef));
            walk->members[walk->member_count] = (ModulesRef){ .name = target->name, .target = target->file, .target_line = target->line, .kind = target->kind };
            walk->member_count += 1u;
        }
    }
    else if (kind == CXCursor_TypeRef || kind == CXCursor_DeclRefExpr || kind == CXCursor_MemberRefExpr || kind == CXCursor_MemberRef || kind == CXCursor_MacroExpansion)
    {
        const CXCursor referenced = clang_getCursorReferenced(cursor);
        const ModulesTarget* const target = clang_Cursor_isNull(referenced) ? NULL : modules_known(walk, referenced);
        if (kind == CXCursor_MacroExpansion)
        {
            modules_handed_over(walk, cursor);
            const uint32_t place = target != NULL && target->name != NULL ? modules_place(walk, cursor, &line) : BUSTER_MODULES_NONE;
            if (place != BUSTER_MODULES_NONE)
            {
                walk->expansions = modules_grow(walk->expansions, &walk->expansion_capacity, walk->expansion_count + 1u, sizeof(ModulesMacro));
                walk->expansions[walk->expansion_count] = (ModulesMacro){ .name = target->name, .file = place, .line = line, .order = walk->order };
                walk->expansion_count += 1u;
            }
        }
        if (target != NULL && target->call != NULL)
        {
            modules_call(walk, cursor, target->call);
        }
        if (target != NULL && target->name != NULL)
        {
            const uint32_t user = modules_place(walk, cursor, &line);
            if (user != BUSTER_MODULES_NONE)
            {
                const bool marked = kind == CXCursor_MemberRefExpr && walk->written != NULL && walk->written[modules_written_at(walk, modules_expression(cursor))] != NULL;
                // `.field = value` in an initializer. The other expression with such a reference, offsetof, has a number's type.
                const bool made = kind == CXCursor_MemberRef && clang_getCursorType(parent).kind == CXType_Void;
                const bool points = kind == CXCursor_TypeRef && modules_points(parent, referenced);
                modules_note(walk, user, line, target->kind, target->name, target->file, target->line, marked || made ? MODULES_WRITES : points ? MODULES_POINTS : MODULES_NAMES);
            }
        }
    }
    else if ((kind == CXCursor_GCCAsmStmt || kind == CXCursor_MSAsmStmt) && modules_enters(walk, cursor))
    {
        modules_call(walk, cursor, BUSTER_MODULES_INSTRUCTION);
    }
    return CXChildVisit_Recurse;
}

static int modules_macro_order(const void* a, const void* b)
{
    const ModulesMacro* const x = a;
    const ModulesMacro* const y = b;
    const int name = strcmp(x->name, y->name);
    return name != 0 ? name : x->order < y->order ? -1 : x->order > y->order ? 1 : 0;
}

static int modules_item_order(const void* a, const void* b)
{
    const ModulesItem* const x = a;
    const ModulesItem* const y = b;
    const uint32_t p[3] = { x->file, x->first, UINT32_MAX - x->last };
    const uint32_t q[3] = { y->file, y->first, UINT32_MAX - y->last };
    int order = 0;
    for (uint32_t i = 0u; order == 0 && i < 3u; i += 1u)
    {
        order = p[i] < q[i] ? -1 : p[i] > q[i] ? 1 : 0;
    }
    return order;
}

// The definition that a line stands in: the one around it, also for the text of a macro that is defined in a function's or a
// structure's middle, and else the macro. BUSTER_MODULES_NONE for none.
static uint32_t modules_item_at(const ModulesWalk* walk, uint32_t file, uint32_t line)
{
    uint32_t low = 0u;
    uint32_t high = walk->item_count;
    while (low < high)
    {
        const uint32_t middle = low + (high - low) / 2u;
        const ModulesItem* const item = &walk->items[middle];
        const bool before = item->file < file || (item->file == file && item->first <= line);
        low = before ? middle + 1u : low;
        high = before ? high : middle;
    }
    uint32_t found = BUSTER_MODULES_NONE;
    bool more = true;
    for (uint32_t back = 0u; more && back < 512u && back < low; back += 1u)
    {
        const ModulesItem* const item = &walk->items[low - 1u - back];
        const bool around = item->file == file && item->first <= line && item->last >= line;
        found = around && (found == BUSTER_MODULES_NONE || item->kind != MODULES_MACRO) ? low - 1u - back : found;
        more = item->file == file && (!around || item->kind == MODULES_MACRO);
    }
    return found;
}

// The module of what stands in a line, by the definition around it.
static uint32_t modules_line_module(const ModulesWalk* walk, uint32_t file, uint32_t line)
{
    const uint32_t item = modules_item_at(walk, file, line);
    const uint32_t given = item != BUSTER_MODULES_NONE ? modules_given(walk->table, file, walk->items[item].name) : BUSTER_MODULES_NONE;
    return given != BUSTER_MODULES_NONE ? given : walk->table->files[file].module;
}

// The definitions of the macro NAME among the sorted ones: the first, and behind the last one.
static uint32_t modules_macro_range(const ModulesWalk* walk, const char* name, uint32_t* end)
{
    uint32_t low = 0u;
    uint32_t high = walk->macro_count;
    while (low < high)
    {
        const uint32_t middle = low + (high - low) / 2u;
        const bool before = strcmp(walk->macros[middle].name, name) < 0;
        low = before ? middle + 1u : low;
        high = before ? high : middle;
    }
    *end = low;
    while (*end < walk->macro_count && strcmp(walk->macros[*end].name, name) == 0)
    {
        *end += 1u;
    }
    return low;
}

// Marks in REACHES, by the first definition of each name, the macros whose text leads to that of the macro OF: OF itself, those
// whose text names it, those whose text names these, and so on.
static void modules_macro_reach(const ModulesWalk* walk, const char* of, bool* reaches)
{
    uint32_t end = 0u;
    memset(reaches, 0, walk->macro_count * sizeof(bool));
    reaches[modules_macro_range(walk, of, &end)] = true;
    for (bool more = true; more;)
    {
        more = false;
        for (uint32_t w = 0u; w < walk->word_count; w += 1u)
        {
            const ModulesWord* const word = &walk->words[w];
            const uint32_t from = word->handed ? BUSTER_MODULES_NONE : modules_macro_range(walk, word->of, &end);
            if (from != BUSTER_MODULES_NONE && !reaches[from])
            {
                const bool pattern = strchr(word->word, '*') != NULL;
                const uint32_t first = pattern ? 0u : modules_macro_range(walk, word->word, &end);
                bool leads = !pattern && first != end && reaches[first];
                for (uint32_t i = 0u; pattern && !leads && i < walk->macro_count; i += 1u)
                {
                    leads = reaches[i] && modules_fits(word->word, walk->macros[i].name);
                }
                reaches[from] = leads;
                more = more || leads;
            }
        }
    }
}

// Notes a definition that comes after the text of the macro OF, which names it: whoever expands that text while this definition
// is the active one uses it, and not who wrote the text. So a list whose rows are expanded with a macro of each user's own is no
// use of the users' by the list.
static void modules_macro_later(ModulesWalk* walk, const char* of, const ModulesMacro* macro, uint32_t until, bool* reaches)
{
    modules_macro_reach(walk, of, reaches);
    for (uint32_t e = 0u; e < walk->expansion_count; e += 1u)
    {
        const ModulesMacro* const expansion = &walk->expansions[e];
        uint32_t end = 0u;
        bool leads = expansion->order > macro->order && expansion->order < until;
        const uint32_t first = leads ? modules_macro_range(walk, expansion->name, &end) : 0u;
        leads = leads && first != end && reaches[first];
        if (leads)
        {
            modules_note(walk, expansion->file, expansion->line, MODULES_MACRO, macro->name, macro->file, macro->line, MODULES_NAMES);
        }
    }
    for (uint32_t w = 0u; w < walk->word_count; w += 1u)
    {
        const ModulesWord* const word = &walk->words[w];
        uint32_t end = 0u;
        const uint32_t first = word->handed && word->order > macro->order && word->order < until ? modules_macro_range(walk, word->word, &end) : 0u;
        if (first != end && reaches[first])
        {
            modules_note(walk, word->file, word->line, MODULES_MACRO, macro->name, macro->file, macro->line, MODULES_NAMES);
        }
    }
}

// The macros that the texts of macros name, and those that expansions hand over by their names. A name can have several
// definitions. What an expansion hands over is the last one before it. What a text names is the last one before the text, whether
// anybody expands the text or not, and any later one. But if the text's own module defines the name too, it is a parameter of the
// text by convention, as the macro of a list's rows: then a later one counts for the place that expands the text under it.
static void modules_macro_words(ModulesWalk* walk)
{
    qsort(walk->macros, walk->macro_count, sizeof(ModulesMacro), modules_macro_order);
    bool* const reaches = calloc((size_t)walk->macro_count + 1u, sizeof(bool));
    const uint32_t word_count = walk->word_count;
    for (uint32_t w = 0u; w < word_count; w += 1u)
    {
        const ModulesWord* const word = &walk->words[w];
        const bool pattern = strchr(word->word, '*') != NULL;
        if (strcmp(word->word, "*") == 0 && walk->table->files[word->file].module != BUSTER_MODULES_NONE)
        {
            walk->strangers = modules_grow(walk->strangers, &walk->stranger_capacity, walk->stranger_count + 1u, sizeof(char*));
            walk->strangers[walk->stranger_count] = modules_text("%s:%u", walk->table->files[word->file].path, word->line);
            walk->stranger_count += 1u;
        }
        uint32_t stop = walk->macro_count;
        for (uint32_t i = pattern ? 0u : modules_macro_range(walk, word->word, &stop); i < stop;)
        {
            uint32_t end = i;
            uint32_t before = 0u; // definitions before the word
            bool own = false;
            while (end < stop && strcmp(walk->macros[end].name, walk->macros[i].name) == 0)
            {
                before += walk->macros[end].order <= word->order ? 1u : 0u;
                own = own || (!word->handed && modules_line_module(walk, walk->macros[end].file, walk->macros[end].line) == modules_line_module(walk, word->file, word->line));
                end += 1u;
            }
            const bool fits = !pattern || (strcmp(word->word, "*") != 0 && modules_fits(word->word, walk->macros[i].name));
            for (uint32_t k = i; fits && k < end; k += 1u)
            {
                const ModulesMacro* const macro = &walk->macros[k];
                const bool counts = walk->table->files[macro->file].module != BUSTER_MODULES_NONE && (!modules_last_alone || k + 1u == end);
                const bool later = !word->handed && k >= i + before;
                if (counts && (k + 1u == i + before || modules_last_alone || (later && !own)))
                {
                    modules_note(walk, word->file, word->line, MODULES_MACRO, macro->name, macro->file, macro->line, MODULES_NAMES);
                }
                else if (counts && later)
                {
                    modules_macro_later(walk, word->of, macro, k + 1u < end ? walk->macros[k + 1u].order : UINT32_MAX, reaches);
                }
            }
            i = end;
        }
    }
    free(reaches);
}

// The directory of clang's own headers, which the library can't find by itself.
static const char* modules_resources(void)
{
    static char directory[PATH_MAX];
    if (directory[0] == '\0')
    {
        char* const command = modules_text("'%s' -print-resource-dir", getenv("CLANG") != NULL ? getenv("CLANG") : "clang");
        FILE* const from = popen(command, "r");
        const bool read = from != NULL && fgets(directory, sizeof(directory), from) != NULL;
        directory[strcspn(directory, "\n")] = '\0';
        if (from == NULL || pclose(from) != 0 || !read)
        {
            modules_die("no clang says where its headers are");
        }
        free(command);
    }
    return directory;
}

static bool modules_quiet; // a program that doesn't parse is no news

static CXTranslationUnit modules_parse(CXIndex index, const ModulesProgram* program, struct CXUnsavedFile* unsaved, uint32_t unsaved_count)
{
    CXTranslationUnit unit = NULL;
    const char* flags[BUSTER_MODULES_FLAGS + 3u];
    memcpy(flags, program->flags, program->flag_count * sizeof(char*));
    flags[program->flag_count] = "-resource-dir";
    flags[program->flag_count + 1u] = modules_resources();
    flags[program->flag_count + 2u] = "-ferror-limit=0";
    const enum CXErrorCode error = clang_parseTranslationUnit2(index, program->main, flags, (int)program->flag_count + 3, unsaved, unsaved_count, CXTranslationUnit_DetailedPreprocessingRecord, &unit);
    if (error != CXError_Success || unit == NULL)
    {
        modules_die("%s: clang can't parse %s", program->name, program->main);
    }
    return unit;
}

// Prints the errors of a parse, but for `quiet`: how many there are.
static uint32_t modules_errors(CXTranslationUnit unit, const char* program, bool quiet)
{
    uint32_t errors = 0u;
    for (unsigned i = 0u; i < clang_getNumDiagnostics(unit); i += 1u)
    {
        const CXDiagnostic diagnostic = clang_getDiagnostic(unit, i);
        if (clang_getDiagnosticSeverity(diagnostic) >= CXDiagnostic_Error)
        {
            errors += 1u;
            if (!quiet && errors <= 5u)
            {
                char* const text = modules_string(clang_formatDiagnostic(diagnostic, clang_defaultDiagnosticDisplayOptions()));
                fprintf(stderr, "modules: %s: %s\n", program, text);
                free(text);
            }
        }
        clang_disposeDiagnostic(diagnostic);
    }
    return errors;
}

static int modules_ref_order(const void* a, const void* b)
{
    const ModulesRef* const x = a;
    const ModulesRef* const y = b;
    const uint32_t p[6] = { x->file, x->line, x->kind, x->target, x->target_line, x->how };
    const uint32_t q[6] = { y->file, y->line, y->kind, y->target, y->target_line, y->how };
    int order = 0;
    for (uint32_t i = 0u; order == 0 && i < 6u; i += 1u)
    {
        order = p[i] < q[i] ? -1 : p[i] > q[i] ? 1 : 0;
    }
    return order != 0 ? order : strcmp(x->name, y->name);
}

// Writes the files that no line of the table has, for each of the table's whether the program has it, the definitions and
// declarations, the fields and enumerators, the calls that reach the system, and each use once: ModulesTree reads it.
static void modules_write(ModulesWalk* walk)
{
    qsort(walk->refs, walk->ref_count, sizeof(ModulesRef), modules_ref_order);
    fprintf(walk->out, "%u %u %u %u\n", walk->stranger_count, walk->item_count, walk->member_count, walk->call_count);
    for (uint32_t i = 0u; i < walk->stranger_count; i += 1u)
    {
        fprintf(walk->out, "%s\n", walk->strangers[i]);
    }
    for (uint32_t f = 0u; f < walk->table->file_count; f += 1u)
    {
        fprintf(walk->out, "%u\n", walk->included[f] ? 1u : 0u);
    }
    for (uint32_t i = 0u; i < walk->item_count; i += 1u)
    {
        const ModulesItem* const item = &walk->items[i];
        const uint32_t around = item->kind == MODULES_MACRO ? modules_item_at(walk, item->file, item->first) : i;
        const uint32_t inside = around != BUSTER_MODULES_NONE && walk->items[around].kind != MODULES_MACRO && around != i ? 1u : 0u;
        fprintf(walk->out, "%u %u %u %u %u %u %u %u %u %s\n", item->file, item->first, item->last, item->place, item->order, (uint32_t)item->kind, (uint32_t)item->gives, item->external ? 1u : 0u, inside, item->name);
    }
    for (uint32_t i = 0u; i < walk->member_count; i += 1u)
    {
        const ModulesRef* const member = &walk->members[i];
        fprintf(walk->out, "%u %u %u %u %s\n", member->target, member->target_line, modules_item_at(walk, member->target, member->target_line), (uint32_t)member->kind, member->name);
    }
    for (uint32_t i = 0u; i < walk->call_count; i += 1u)
    {
        const ModulesRef* const call = &walk->calls[i];
        fprintf(walk->out, "%u %u %u %s\n", call->file, call->line, modules_item_at(walk, call->file, call->line), call->name);
    }
    for (uint32_t i = 0u; i < walk->ref_count; i += 1u)
    {
        const ModulesRef* const ref = &walk->refs[i];
        if (i == 0u || modules_ref_order(ref - 1, ref) != 0)
        {
            fprintf(walk->out, "%u %u %u %u %u %u %u %u %s\n", ref->file, ref->line, modules_item_at(walk, ref->file, ref->line), ref->target, ref->target_line,
                    modules_item_at(walk, ref->target, ref->target_line), (uint32_t)ref->kind, (uint32_t)ref->how, ref->name);
        }
    }
}

// Writes a program's uses to OUT, a line each.
static bool modules_walk(const ModulesTable* table, const char* root, const ModulesProgram* program, struct CXUnsavedFile* unsaved, uint32_t unsaved_count, FILE* out)
{
    const CXIndex index = clang_createIndex(0, 0);
    ModulesWalk walk = {
        .table = table,
        .unit = modules_parse(index, program, unsaved, unsaved_count),
        .out = out,
        .root = root,
        .root_length = strlen(root),
        .target_mask = (1u << 18) - 1u,
        .last_place = BUSTER_MODULES_NONE,
        .included = calloc((size_t)table->file_count + 1u, sizeof(bool)),
    };
    const bool good = modules_errors(walk.unit, program->name, modules_quiet) == 0u;
    walk.targets = calloc((size_t)walk.target_mask + 1u, sizeof(ModulesTarget));
    if (walk.targets == NULL || walk.included == NULL)
    {
        modules_die("out of memory");
    }
    if (good)
    {
        clang_getInclusions(walk.unit, modules_included, &walk);
        clang_visitChildren(clang_getTranslationUnitCursor(walk.unit), modules_visit, &walk);
        qsort(walk.items, walk.item_count, sizeof(ModulesItem), modules_item_order);
        modules_macro_words(&walk);
        modules_write(&walk);
    }
    for (uint32_t i = 0u; i <= walk.target_mask; i += 1u)
    {
        free(walk.targets[i].name);
    }
    free(walk.targets);
    free(walk.included);
    clang_disposeTranslationUnit(walk.unit);
    clang_disposeIndex(index);
    return good;
}

// ---------------------------------------------------------------------------
// One program's definitions and uses, as another process has walked it
// ---------------------------------------------------------------------------

typedef struct ModulesPlace ModulesPlace;
struct ModulesPlace
{
    uint32_t file; // the user's
    uint32_t line;
    uint32_t item; // the definition around it, or BUSTER_MODULES_NONE
    uint32_t target; // the name's own file
    uint32_t target_line;
    uint32_t target_item;
    ModulesKind kind;
    ModulesHow how;
    char* name;
};

typedef struct ModulesTree ModulesTree;
struct ModulesTree
{
    char** strangers;
    uint32_t stranger_count;
    bool* included; // for each file of the table
    ModulesItem* items;
    uint32_t item_count;
    ModulesPlace* members; // fields and enumerators, by what a use of one would say of its definition
    uint32_t member_count;
    ModulesPlace* calls; // that reach the system
    uint32_t call_count;
    ModulesPlace* uses;
    uint32_t use_count;
    uint32_t use_capacity;
};

// A copy of a name that stays until the end.
static char* modules_keep(const char* name)
{
    static char* block;
    static size_t left;
    const size_t bytes = strlen(name) + 1u;
    if (bytes > left)
    {
        left = bytes > (1u << 20) ? bytes : 1u << 20;
        block = malloc(left);
        if (block == NULL)
        {
            modules_die("out of memory");
        }
    }
    char* const kept = memcpy(block, name, bytes);
    block += bytes;
    left -= bytes;
    return kept;
}

static ModulesTree modules_tree(const ModulesTable* table, uint32_t program, FILE* in)
{
    ModulesTree tree = { 0 };
    char name[4096];
    rewind(in);
    bool good = fscanf(in, "%u %u %u %u", &tree.stranger_count, &tree.item_count, &tree.member_count, &tree.call_count) == 4;
    tree.strangers = calloc((size_t)tree.stranger_count + 1u, sizeof(char*));
    tree.items = calloc((size_t)tree.item_count + 1u, sizeof(ModulesItem));
    tree.members = calloc((size_t)tree.member_count + 1u, sizeof(ModulesPlace));
    tree.calls = calloc((size_t)tree.call_count + 1u, sizeof(ModulesPlace));
    for (uint32_t i = 0u; good && i < tree.stranger_count; i += 1u)
    {
        good = fscanf(in, "%4095s", name) == 1;
        tree.strangers[i] = modules_keep(name);
    }
    tree.included = calloc((size_t)table->file_count + 1u, sizeof(bool));
    for (uint32_t f = 0u; good && f < table->file_count; f += 1u)
    {
        uint32_t has = 0u;
        good = fscanf(in, "%u", &has) == 1 && has <= 1u;
        tree.included[f] = has != 0u;
    }
    for (uint32_t i = 0u; good && i < tree.item_count; i += 1u)
    {
        ModulesItem item = { 0 };
        uint32_t kind = 0u;
        uint32_t gives = 0u;
        uint32_t external = 0u;
        uint32_t inside = 0u;
        good = fscanf(in, "%u %u %u %u %u %u %u %u %u %4095s", &item.file, &item.first, &item.last, &item.place, &item.order, &kind, &gives, &external, &inside, name) == 10 && kind < MODULES_KINDS && gives < MODULES_GIVES;
        item.kind = (ModulesKind)kind;
        item.gives = (ModulesGives)gives;
        item.external = external != 0u;
        item.inside = inside != 0u;
        item.name = modules_keep(name);
        tree.items[i] = item;
    }
    for (uint32_t i = 0u; good && i < tree.member_count; i += 1u)
    {
        ModulesPlace member = { 0 };
        uint32_t kind = 0u;
        good = fscanf(in, "%u %u %u %u %4095s", &member.target, &member.target_line, &member.target_item, &kind, name) == 5 && kind < MODULES_KINDS;
        member.kind = (ModulesKind)kind;
        member.name = modules_keep(name);
        tree.members[i] = member;
    }
    for (uint32_t i = 0u; good && i < tree.call_count; i += 1u)
    {
        ModulesPlace call = { 0 };
        good = fscanf(in, "%u %u %u %4095s", &call.file, &call.line, &call.item, name) == 4;
        call.name = modules_keep(name);
        tree.calls[i] = call;
    }
    int words = 0;
    while (good && words != EOF)
    {
        ModulesPlace use = { 0 };
        uint32_t kind = 0u;
        uint32_t how = 0u;
        words = fscanf(in, "%u %u %u %u %u %u %u %u %4095s", &use.file, &use.line, &use.item, &use.target, &use.target_line, &use.target_item, &kind, &how, name);
        good = words == EOF || (words == 9 && kind < MODULES_KINDS && how <= MODULES_POINTS);
        if (words == 9)
        {
            use.kind = (ModulesKind)kind;
            use.how = (ModulesHow)how;
            use.name = modules_keep(name);
            tree.uses = modules_grow(tree.uses, &tree.use_capacity, tree.use_count + 1u, sizeof(ModulesPlace));
            tree.uses[tree.use_count] = use;
            tree.use_count += 1u;
        }
    }
    if (!good || ferror(in))
    {
        modules_die("%s: the walk's answer can't be read behind %s", table->programs[program].name, name);
    }
    return tree;
}

// Walks a program in a process of its own, with some files' text from memory, whose answer FROM has once it has ended.
static pid_t modules_start(const ModulesTable* table, const char* root, uint32_t program, struct CXUnsavedFile* unsaved, uint32_t unsaved_count, FILE** from)
{
    *from = tmpfile();
    fflush(NULL);
    const pid_t child = *from != NULL ? fork() : -1;
    if (child == 0)
    {
        const bool walked = modules_walk(table, root, &table->programs[program], unsaved, unsaved_count, *from);
        _exit(fflush(*from) == 0 && walked ? 0 : 1);
    }
    return child;
}

static bool modules_ended(pid_t child)
{
    int status = 0;
    return child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

// ---------------------------------------------------------------------------
// All programs' uses
// ---------------------------------------------------------------------------

// One name of a module that a file of another one uses.
typedef struct ModulesUse ModulesUse;
struct ModulesUse
{
    uint32_t user;  // modules
    uint32_t owner;
    ModulesKind kind;
    uint32_t user_file;
    uint32_t file; // of the definition
    uint32_t line; // the first
    uint32_t programs;
    const char* name;
    const char* item; // in which it is used first
    bool writes;
};

// A call that reaches the system.
typedef struct ModulesCall ModulesCall;
struct ModulesCall
{
    uint32_t file;
    uint32_t line;
    uint32_t programs;
    const char* name;
    const char* item; // the definition around it
};

typedef struct ModulesUses ModulesUses;
struct ModulesUses
{
    ModulesUse* items;
    uint32_t count;
    uint32_t capacity;
    ModulesCall* calls;
    uint32_t call_count;
    uint32_t call_capacity;
    char** strangers; // files that no line of the table has
    uint32_t stranger_count;
    uint32_t stranger_capacity;
};

static int modules_use_name(const ModulesUse* x, const ModulesUse* y)
{
    const uint32_t a[3] = { x->user, x->owner, (uint32_t)x->kind };
    const uint32_t b[3] = { y->user, y->owner, (uint32_t)y->kind };
    int order = 0;
    for (uint32_t i = 0u; order == 0 && i < 3u; i += 1u)
    {
        order = a[i] < b[i] ? -1 : a[i] > b[i] ? 1 : 0;
    }
    return order != 0 ? order : strcmp(x->name, y->name);
}

static int modules_use_order(const void* a, const void* b)
{
    const ModulesUse* const x = a;
    const ModulesUse* const y = b;
    const int name = modules_use_name(x, y);
    const int file = x->user_file < y->user_file ? -1 : x->user_file > y->user_file ? 1 : 0;
    return name != 0 ? name : file != 0 ? file : x->line < y->line ? -1 : x->line > y->line ? 1 : 0;
}

// The module of a definition, or of a line in FILE that stands in none.
static uint32_t modules_module(const ModulesTable* table, const ModulesTree* tree, uint32_t file, uint32_t item)
{
    const uint32_t given = item != BUSTER_MODULES_NONE ? modules_given(table, file, tree->items[item].name) : BUSTER_MODULES_NONE;
    return given != BUSTER_MODULES_NONE ? given : table->files[file].module;
}

// The module of a name that is used: a field's own one, if the table says so, and else its definition's. A switch has none.
static uint32_t modules_owner(const ModulesTable* table, const ModulesTree* tree, const ModulesPlace* use)
{
    const uint32_t field = use->kind == MODULES_FIELD ? modules_given(table, BUSTER_MODULES_NONE, use->name) : BUSTER_MODULES_NONE;
    bool given = false;
    for (uint32_t s = 0u; use->kind == MODULES_MACRO && !given && s < table->switch_count; s += 1u)
    {
        given = strcmp(table->switches[s], use->name) == 0;
    }
    return given ? BUSTER_MODULES_NONE : field != BUSTER_MODULES_NONE ? field : modules_module(table, tree, use->target, use->target_item);
}

// Keeps the name of a file that the table doesn't have, once.
static void modules_stranger(ModulesUses* uses, const char* name)
{
    bool known = false;
    for (uint32_t i = 0u; !known && i < uses->stranger_count; i += 1u)
    {
        known = strcmp(uses->strangers[i], name) == 0;
    }
    if (!known)
    {
        uses->strangers = modules_grow(uses->strangers, &uses->stranger_capacity, uses->stranger_count + 1u, sizeof(char*));
        uses->strangers[uses->stranger_count] = strdup(name);
        uses->stranger_count += 1u;
    }
}

// Which uses are read: those of another module's names, also those inside a module, or all of them as they are, which are
// printed for a script: program, user's file, line, kind and definition, the name's file, line, kind and definition, the
// name's own kind, how it is used (r, w for writes, p for a structure behind a pointer) and the name. Before them stand the
// definitions and declarations: program, file, first and last line, the name's line (0 for an assertion), kind, what it gives,
// linkage and name. An assertion has the kind and the name of what it goes with.
typedef enum ModulesTake ModulesTake;
enum ModulesTake
{
    MODULES_ACROSS,
    MODULES_ALL,
    MODULES_RAW,
};

static void modules_print_raw(const ModulesTable* table, const ModulesTree* tree, uint32_t program)
{
    const char* const name = table->programs[program].name;
    for (uint32_t i = 0u; i < tree->item_count; i += 1u)
    {
        const ModulesItem* const item = &tree->items[i];
        fprintf(modules_out, "%s %s %u-%u %u %s %s %s %s\n", name, table->files[item->file].path, item->first, item->last, item->place, modules_kinds[item->kind],
                modules_gives[item->inside ? MODULES_GIVES_INSIDE : item->gives], item->external ? "external" : "internal", item->name);
    }
    for (uint32_t i = 0u; i < tree->use_count; i += 1u)
    {
        const ModulesPlace* const use = &tree->uses[i];
        const ModulesItem* const user = use->item != BUSTER_MODULES_NONE ? &tree->items[use->item] : NULL;
        const ModulesItem* const item = use->target_item != BUSTER_MODULES_NONE ? &tree->items[use->target_item] : NULL;
        fprintf(modules_out, "%s %s %u %s %s %s %u %s %s %s %c %s\n", name, table->files[use->file].path, use->line, user != NULL ? modules_kinds[user->kind] : "-", user != NULL ? user->name : "-",
               table->files[use->target].path, use->target_line, item != NULL ? modules_kinds[item->kind] : "-", item != NULL ? item->name : "-", modules_kinds[use->kind], "rwp"[use->how], use->name);
    }
}

// Adds a program's uses.
static void modules_take(const ModulesTable* table, ModulesUses* uses, const ModulesTree* tree, uint32_t program, bool inside)
{
    for (uint32_t i = 0u; i < tree->stranger_count; i += 1u)
    {
        modules_stranger(uses, tree->strangers[i]);
    }
    for (uint32_t f = 0u; f < table->file_count; f += 1u)
    {
        table->files[f].included = table->files[f].included || tree->included[f];
    }
    for (uint32_t i = 0u; i < tree->item_count; i += 1u)
    {
        if (!tree->items[i].inside)
        {
            (void)modules_module(table, tree, tree->items[i].file, i); // which lines of the table some definition needs
        }
    }
    for (uint32_t i = 0u; i < tree->call_count; i += 1u)
    {
        const ModulesPlace* const call = &tree->calls[i];
        const char* const item = call->item != BUSTER_MODULES_NONE ? tree->items[call->item].name : "-";
        uint32_t at = 0u;
        while (at < uses->call_count && (uses->calls[at].file != call->file || uses->calls[at].line != call->line || strcmp(uses->calls[at].name, call->name) != 0 || strcmp(uses->calls[at].item, item) != 0))
        {
            at += 1u;
        }
        if (at == uses->call_count)
        {
            uses->calls = modules_grow(uses->calls, &uses->call_capacity, uses->call_count + 1u, sizeof(ModulesCall));
            uses->calls[at] = (ModulesCall){ .file = call->file, .line = call->line, .name = call->name, .item = item };
            uses->call_count += 1u;
        }
        uses->calls[at].programs |= 1u << program;
    }
    for (uint32_t i = 0u; i < tree->use_count; i += 1u)
    {
        const ModulesPlace* const use = &tree->uses[i];
        const uint32_t from = modules_module(table, tree, use->file, use->item);
        const uint32_t to = modules_owner(table, tree, use);
        const bool known = from != BUSTER_MODULES_NONE && to != BUSTER_MODULES_NONE;
        // A structure behind a pointer needs no definition, so inside an area this isn't a use of its module.
        const bool name_alone = known && use->how == MODULES_POINTS && table->modules[from].area == table->modules[to].area;
        if ((from != to || inside) && known && !name_alone)
        {
            uses->items = modules_grow(uses->items, &uses->capacity, uses->count + 1u, sizeof(ModulesUse));
            uses->items[uses->count] = (ModulesUse){
                .user = from,
                .owner = to,
                .kind = use->kind,
                .user_file = use->file,
                .file = use->target,
                .line = use->line,
                .programs = 1u << program,
                .writes = use->how == MODULES_WRITES,
                .name = use->name,
                .item = use->item != BUSTER_MODULES_NONE ? tree->items[use->item].name : "-",
            };
            uses->count += 1u;
        }
    }
}

// By owner, kind and name, then by user.
static int modules_offer_order(const void* a, const void* b)
{
    const ModulesUse* const x = a;
    const ModulesUse* const y = b;
    int order = x->owner < y->owner ? -1 : x->owner > y->owner ? 1 : x->kind < y->kind ? -1 : x->kind > y->kind ? 1 : 0;
    order = order != 0 ? order : strcmp(x->name, y->name);
    return order != 0 ? order : x->user < y->user ? -1 : x->user > y->user ? 1 : x->file < y->file ? -1 : x->file > y->file ? 1 : 0;
}

// Sorts the uses and joins those of one name by one file.
static void modules_join(ModulesUses* uses)
{
    uint32_t kept = 0u;
    qsort(uses->items, uses->count, sizeof(ModulesUse), modules_use_order);
    for (uint32_t i = 0u; i < uses->count; i += 1u)
    {
        ModulesUse* const last = kept != 0u ? &uses->items[kept - 1u] : NULL;
        if (last != NULL && last->user_file == uses->items[i].user_file && modules_use_name(last, &uses->items[i]) == 0)
        {
            last->programs |= uses->items[i].programs;
            last->writes = last->writes || uses->items[i].writes;
        }
        else
        {
            uses->items[kept] = uses->items[i];
            kept += 1u;
        }
    }
    uses->count = kept;
}

// The uses of all wanted programs, which are walked side by side.
static ModulesUses modules_uses(const ModulesTable* table, const char* root, ModulesTake take)
{
    ModulesUses uses = { 0 };
    FILE* files[BUSTER_MODULES_PROGRAMS] = { 0 };
    pid_t children[BUSTER_MODULES_PROGRAMS] = { 0 };
    bool good = true;
    (void)modules_resources(); // once for all
    for (uint32_t p = 0u; p < table->program_count; p += 1u)
    {
        if (table->programs[p].wanted)
        {
            children[p] = modules_start(table, root, p, modules_memory, modules_memory_count, &files[p]);
        }
    }
    for (uint32_t p = 0u; p < table->program_count; p += 1u)
    {
        const bool ended = !table->programs[p].wanted || modules_ended(children[p]);
        good = good && ended;
        if (table->programs[p].wanted && ended)
        {
            const ModulesTree tree = modules_tree(table, p, files[p]);
            if (take == MODULES_RAW)
            {
                modules_print_raw(table, &tree, p);
            }
            else
            {
                modules_take(table, &uses, &tree, p, take == MODULES_ALL);
            }
            free(tree.uses);
            free(tree.members);
            free(tree.calls);
            free(tree.items);
            free(tree.strangers);
            free(tree.included);
        }
        if (files[p] != NULL)
        {
            fclose(files[p]);
        }
    }
    if (!good)
    {
        modules_die("a program can't be read");
    }
    modules_join(&uses);
    return uses;
}

// ---------------------------------------------------------------------------
// The judge
// ---------------------------------------------------------------------------

static void modules_print_programs(const ModulesTable* table, uint32_t programs)
{
    for (uint32_t p = 0u; p < table->program_count; p += 1u)
    {
        if (((programs >> p) & 1u) != 0u)
        {
            fprintf(modules_out, " %s", table->programs[p].name);
        }
    }
}

static uint32_t modules_wanted(const ModulesTable* table)
{
    uint32_t wanted = 0u;
    for (uint32_t p = 0u; p < table->program_count; p += 1u)
    {
        wanted |= table->programs[p].wanted ? 1u << p : 0u;
    }
    return wanted;
}

static char* modules_memory_text(const char* path)
{
    char* text = NULL;
    for (uint32_t i = 0u; i < modules_memory_count; i += 1u)
    {
        text = strcmp(modules_memory[i].Filename, path) == 0 ? strdup(modules_memory[i].Contents) : text;
    }
    return text != NULL ? text : modules_read(path);
}

// Whether a module, or the module of a file, is one that the command asks about.
static bool modules_asked(const ModulesTable* table, uint32_t module)
{
    return table->only == BUSTER_MODULES_NONE || (module != BUSTER_MODULES_NONE && table->modules[module].area == table->only);
}

// Whether a file that no line has is one that the command asks about: of a single area only those that stand beside its files.
static bool modules_beside(const ModulesTable* table, const char* stranger)
{
    const char* const slash = strrchr(stranger, '/');
    const size_t length = slash != NULL ? (size_t)(slash - stranger) + 1u : 0u;
    bool beside = table->only == BUSTER_MODULES_NONE;
    for (uint32_t f = 0u; !beside && f < table->file_count; f += 1u)
    {
        const char* const path = table->files[f].path;
        const char* const end = strrchr(path, '/');
        beside = modules_asked(table, table->files[f].module) && (end != NULL ? (size_t)(end - path) + 1u : 0u) == length && memcmp(path, stranger, length) == 0;
    }
    return beside;
}

// The file that a line of FILE includes, as the table names it, or null: for a line that is no #include, and for the system's headers.
static char* modules_include(const char* file, const char* line)
{
    const char* at = line + strspn(line, " \t");
    at = *at == '#' ? at + 1 + strspn(at + 1, " \t") : "";
    at = strncmp(at, "include", 7u) == 0 ? at + 7 + strspn(at + 7, " \t") : "";
    const char* const end = *at == '"' ? strchr(at + 1, '"') : *at == '<' ? strchr(at + 1, '>') : NULL;
    char* path = NULL;
    if (end != NULL && *at == '<')
    {
        const bool ours = strncmp(at + 1, "buster/", 7u) == 0 || strncmp(at + 1, "tests/", 6u) == 0;
        path = ours ? modules_text("src/%.*s", (int)(end - at - 1), at + 1) : NULL;
    }
    else if (end != NULL)
    {
        const char* const slash = strrchr(file, '/');
        path = modules_text("%.*s%.*s", slash != NULL ? (int)(slash - file) + 1 : 0, file, (int)(end - at - 1), at + 1);
        for (char* up = strstr(path, "/../"); up != NULL && up != path; up = strstr(path, "/../"))
        {
            char* start = up;
            while (start != path && start[-1] != '/')
            {
                start -= 1;
            }
            memmove(start, up + 4, strlen(up + 4) + 1u);
        }
    }
    return path;
}

static bool modules_ends(const char* text, const char* end)
{
    return strlen(text) >= strlen(end) && strcmp(text + strlen(text) - strlen(end), end) == 0;
}

// The #include lines in an area whose modules are compiled alone, which is one with tests: a file includes headers of its own module and those of earlier
// ones, but not what these keep for themselves. Returns the number of problems.
static uint32_t modules_judge_includes(const ModulesTable* table, uint32_t* lines)
{
    uint32_t problems = 0u;
    uint32_t areas = 0u;
    for (uint32_t i = 0u; i < table->test_count; i += 1u)
    {
        areas |= 1u << table->modules[table->tests[i].module].area;
    }
    for (uint32_t f = 0u; f < table->file_count; f += 1u)
    {
        const char* const path = table->files[f].path;
        const uint32_t user = table->files[f].module;
        const bool looks = user != BUSTER_MODULES_NONE && ((areas >> table->modules[user].area) & 1u) != 0u && modules_asked(table, user);
        char* const text = looks ? modules_memory_text(path) : NULL;
        if (looks && text == NULL)
        {
            modules_die("can't read %s", path);
        }
        uint32_t number = 1u;
        for (char* line = text; line != NULL && *line != '\0'; number += 1u)
        {
            const size_t length = strcspn(line, "\n");
            char* const next = line[length] != '\0' ? line + length + 1u : line + length;
            line[length] = '\0';
            char* const included = modules_include(path, line);
            const uint32_t place = included != NULL ? modules_find_file(table, included) : BUSTER_MODULES_NONE;
            const uint32_t owner = place != BUSTER_MODULES_NONE ? table->files[place].module : BUSTER_MODULES_NONE;
            const char* const wrong = included == NULL || owner == user ? NULL
                                      : owner == BUSTER_MODULES_NONE    ? "which is no module's"
                                      : modules_ends(included, ".c")    ? "another module's code"
                                      : modules_ends(included, "_internal.h") ? "which another module keeps for itself"
                                      : !modules_ordered(table, user, owner)  ? "whose module comes later or stands apart"
                                                                              : NULL;
            if (wrong != NULL)
            {
                problems += 1u;
                fprintf(modules_out, "%s:%u: %s includes %s, %s\n", path, number, table->modules[user].name, included, wrong);
            }
            *lines += included != NULL ? 1u : 0u;
            free(included);
            line = next;
        }
        free(text);
    }
    return problems;
}

// Which attribute counts at a line of a program's one file.
typedef enum ModulesInside
{
    MODULES_INSIDE_NONE,
    MODULES_INSIDE_HEADERS, // functions and global variables stay in the program
    MODULES_INSIDE_CODE,    // functions do. A variable that is `static` in the code does by itself, and clang refuses the attribute there
    MODULES_INSIDE_OTHER,
} ModulesInside;

#define BUSTER_MODULES_ATTRIBUTE "#pragma clang attribute"
#define BUSTER_MODULES_INTERNAL BUSTER_MODULES_ATTRIBUTE " push(__attribute__((internal_linkage)), apply_to = "

// Whether a file reads <assert.h>. It has no include guard, and glibc 2.44 has none around its declarations either. Inside of the attribute clang refuses them, since the
// system's headers in front have declared them without it. CI's glibc doesn't show it.
static bool modules_reads_assert(const char* path)
{
    char* const text = modules_memory_text(path);
    bool found = false;
    for (const char* line = text; !found && line != NULL; line = strchr(line, '\n') != NULL ? strchr(line, '\n') + 1 : NULL)
    {
        const char* const word = *line == '#' ? line + 1u + strspn(line + 1u, " \t") : "";
        found = strncmp(word, "include", 7u) == 0 && strncmp(word + 7u + strspn(word + 7u, " \t"), "<assert.h>", 10u) == 0;
    }
    free(text);
    return found;
}

// What is wrong with a file that a program's one file includes where `inside` counts, or null.
static const char* modules_whole_fault(const ModulesTable* table, const ModulesWhole* whole, const char* included, ModulesInside inside)
{
    const uint32_t place = modules_find_file(table, included);
    const uint32_t module = place != BUSTER_MODULES_NONE ? table->files[place].module : BUSTER_MODULES_NONE;
    bool listed = false;
    bool owner = false;
    for (uint32_t i = 0u; whole->front[i] != NULL; i += 1u)
    {
        const uint32_t front = modules_find_file(table, whole->front[i]);
        listed = listed || strcmp(whole->front[i], included) == 0;
        owner = owner || (module != BUSTER_MODULES_NONE && table->files[front].module == module);
    }
    const bool code = modules_ends(included, ".c");
    const ModulesInside wanted = listed || (code && owner) ? MODULES_INSIDE_NONE : code ? MODULES_INSIDE_CODE : MODULES_INSIDE_HEADERS;
    return inside == wanted && inside != MODULES_INSIDE_NONE && modules_reads_assert(included) ? "includes <assert.h>, which stands in front of the attribute alone"
           : inside == wanted                              ? NULL
           : inside == MODULES_INSIDE_OTHER                ? "stands behind an attribute that isn't one of the two"
           : wanted == MODULES_INSIDE_NONE                 ? "stands inside of the attribute, and belongs outside"
           : inside == MODULES_INSIDE_NONE                 ? "stands outside of the attribute, so that others could see its names"
           : wanted == MODULES_INSIDE_CODE                 ? "is code, and stands inside of the attribute for headers"
                                                           : "is a header, and stands inside of the attribute for code";
}

// The programs' one files (docs/structure.md, "Build"): each has every file of code of the modules that it has, once, everything stands inside of the
// attribute that it needs, and the entry comes last. A file at the wrong place compiles and runs, but clang then makes other code. Returns the number of
// problems.
static uint32_t modules_judge_wholes(const ModulesTable* table)
{
    uint32_t problems = 0u;
    for (uint32_t w = 0u; w < table->whole_count; w += 1u)
    {
        const ModulesWhole* const whole = &table->wholes[w];
        char* const text = modules_memory_text(whole->path);
        if (text == NULL)
        {
            modules_die("can't read %s", whole->path);
        }
        uint32_t* const seen = calloc((size_t)table->file_count + 1u, sizeof(uint32_t));
        ModulesInside inside = MODULES_INSIDE_NONE;
        char* last = NULL;
        uint32_t number = 1u;
        bool ships = false;
        for (uint32_t p = 0u; p < table->program_count; p += 1u)
        {
            ships = ships || strcmp(table->programs[p].main, whole->path) == 0;
        }
        for (char* line = text; *line != '\0'; number += 1u)
        {
            const size_t length = strcspn(line, "\n");
            char* const next = line[length] != '\0' ? line + length + 1u : line + length;
            line[length] = '\0';
            if (strncmp(line, BUSTER_MODULES_ATTRIBUTE, sizeof(BUSTER_MODULES_ATTRIBUTE) - 1u) == 0)
            {
                inside = strcmp(line, BUSTER_MODULES_ATTRIBUTE " pop") == 0                                      ? MODULES_INSIDE_NONE
                         : strcmp(line, BUSTER_MODULES_INTERNAL "any(function, variable(is_global)))") == 0 ? MODULES_INSIDE_HEADERS
                         : strcmp(line, BUSTER_MODULES_INTERNAL "function)") == 0                           ? MODULES_INSIDE_CODE
                                                                                                            : MODULES_INSIDE_OTHER;
            }
            char* const included = modules_include(whole->path, line);
            if (included != NULL)
            {
                const uint32_t place = modules_find_file(table, included);
                const bool entry = strcmp(included, whole->entry) == 0;
                const bool again = place != BUSTER_MODULES_NONE && seen[place] != 0u;
                const char* const fault = again                                              ? "is there twice"
                                          : last != NULL && strcmp(last, whole->entry) == 0 ? "stands behind the entry"
                                          : entry && inside != MODULES_INSIDE_NONE           ? "is the entry, and stands inside of the attribute"
                                          : entry                                            ? NULL
                                                                                             : modules_whole_fault(table, whole, included, inside);
                if (fault != NULL)
                {
                    problems += 1u;
                    fprintf(modules_out, "%s:%u: %s %s\n", whole->path, number, included, fault);
                }
                // The entry's module has the entries of the other programs too.
                if (place != BUSTER_MODULES_NONE && !entry)
                {
                    seen[place] += 1u;
                }
                free(last);
                last = included;
            }
            line = next;
        }
        if (last == NULL || strcmp(last, whole->entry) != 0)
        {
            problems += 1u;
            fprintf(modules_out, "%s: %s isn't the last file that it includes\n", whole->path, whole->entry);
        }
        for (uint32_t f = 0u; f < table->file_count; f += 1u)
        {
            // Of a module that has other code there, and in a program that ships also of one whose header stands in front: its functions can be weak, and one that
            // isn't there is then a null pointer. Without the code of any other header clang refuses the file, if the program uses it.
            const uint32_t module = table->files[f].module;
            bool has = false;
            for (uint32_t g = 0u; module != BUSTER_MODULES_NONE && g < table->file_count; g += 1u)
            {
                has = has || (table->files[g].module == module && seen[g] != 0u && modules_ends(table->files[g].path, ".c"));
            }
            for (uint32_t i = 0u; ships && module != BUSTER_MODULES_NONE && whole->front[i] != NULL; i += 1u)
            {
                has = has || table->files[modules_find_file(table, whole->front[i])].module == module;
            }
            if (has && seen[f] == 0u && modules_ends(table->files[f].path, ".c"))
            {
                problems += 1u;
                fprintf(modules_out, "%s: %s isn't there, but others of %s are\n", whole->path, table->files[f].path, table->modules[module].name);
            }
        }
        for (uint32_t i = 0u; whole->front[i] != NULL; i += 1u)
        {
            if (seen[modules_find_file(table, whole->front[i])] == 0u)
            {
                problems += 1u;
                fprintf(modules_out, "%s:%u: %s doesn't include %s\n", table->path, whole->line, whole->path, whole->front[i]);
            }
        }
        free(last);
        free(seen);
        free(text);
    }
    return problems;
}

// The calls that reach the system past the one module that may, and the exceptions that nothing needs. The rule is that module's, so a check of its area
// alone looks at all areas where the rule counts. Returns the number of problems.
static uint32_t modules_judge_calls(const ModulesTable* table, const ModulesUses* uses, bool whole, bool quiet)
{
    uint32_t problems = 0u;
    const bool all = table->way != BUSTER_MODULES_NONE && modules_asked(table, table->way);
    for (uint32_t i = 0u; i < uses->call_count; i += 1u)
    {
        const ModulesCall* const call = &uses->calls[i];
        const uint32_t module = table->files[call->file].module;
        const bool counts = module != BUSTER_MODULES_NONE && module != table->way && ((table->way_areas >> table->modules[module].area) & 1u) != 0u && (all || modules_asked(table, module));
        bool allowed = !counts;
        for (uint32_t p = 0u; counts && p < table->past_count; p += 1u)
        {
            const bool fits = table->pasts[p].file == call->file && modules_fits(table->pasts[p].pattern, call->item);
            table->pasts[p].used = table->pasts[p].used || fits;
            allowed = allowed || fits;
        }
        problems += allowed ? 0u : 1u;
        if (!allowed && !quiet)
        {
            fprintf(modules_out, "%s:%u: %s of %s reaches the system by %s, which only %s may, in", table->files[call->file].path, call->line, call->item, table->modules[module].name, call->name,
                    table->modules[table->way].name);
            modules_print_programs(table, call->programs);
            fprintf(modules_out, "\n");
        }
    }
    for (uint32_t p = 0u; whole && p < table->past_count; p += 1u)
    {
        if (!table->pasts[p].used && (all || modules_asked(table, table->files[table->pasts[p].file].module)))
        {
            problems += 1u;
            fprintf(modules_out, "%s:%u: nothing that %s names reaches the system by itself\n", table->path, table->pasts[p].line, table->pasts[p].pattern);
        }
    }
    return problems;
}

// How many uses the table doesn't allow, and how many of its lines nothing needs. Prints each, but for `quiet`.
static uint32_t modules_judge(const ModulesTable* table, const ModulesUses* uses, bool quiet)
{
    const uint32_t wanted = modules_wanted(table);
    uint32_t* const needed = calloc((size_t)table->circle_count + 1u, sizeof(uint32_t));
    uint32_t problems = 0u;
    uint32_t against = 0u;
    for (uint32_t i = 0u; i < uses->stranger_count; i += 1u)
    {
        const char* const stranger = uses->strangers[i];
        const bool counts = modules_beside(table, stranger);
        problems += counts ? 1u : 0u;
        if (counts && !quiet)
        {
            const bool place = strchr(stranger, ':') != NULL;
            fprintf(modules_out, place ? "%s: ## joins nothing but parameters here, so %s can't say which macros that makes\n" : "%s: no line of %s has this file\n", stranger, table->path);
        }
    }
    for (uint32_t i = 0u; i < uses->count; i += 1u)
    {
        const ModulesUse* const use = &uses->items[i];
        if (modules_asked(table, use->user) && !modules_ordered(table, use->user, use->owner))
        {
            uint32_t allowed = 0u;
            for (uint32_t c = 0u; c < table->circle_count; c += 1u)
            {
                const ModulesCircle* const circle = &table->circles[c];
                if (circle->user == use->user && circle->owner == use->owner && circle->kind == use->kind && strcmp(circle->name, use->name) == 0)
                {
                    allowed |= circle->programs;
                    needed[c] |= use->programs;
                }
            }
            against += 1u;
            if ((use->programs & ~allowed) != 0u)
            {
                problems += 1u;
                if (!quiet)
                {
                    const uint32_t to = table->modules[use->owner].area;
                    const ModulesArea* const from = &table->areas[table->modules[use->user].area];
                    const bool closed = from != &table->areas[to] && ((from->hooks >> to) & 1u) == 0u;
                    fprintf(modules_out, "%s:%u: %s uses the %s %s of %s, which comes later or stands apart%s, in", table->files[use->user_file].path, use->line, table->modules[use->user].name,
                           modules_kinds[use->kind], use->name, table->modules[use->owner].name, closed ? ", and no hook may lead there" : "");
                    modules_print_programs(table, use->programs & ~allowed);
                    fprintf(modules_out, "\n");
                }
            }
        }
    }
    for (uint32_t c = 0u; c < table->circle_count; c += 1u)
    {
        const ModulesCircle* const circle = &table->circles[c];
        const uint32_t idle = modules_asked(table, circle->user) ? circle->programs & wanted & ~needed[c] : 0u;
        if (idle != 0u)
        {
            problems += 1u;
            if (!quiet)
            {
                fprintf(modules_out, "%s:%u: %s no longer uses the %s %s of %s in", table->path, circle->line, table->modules[circle->user].name, modules_kinds[circle->kind], circle->name,
                       table->modules[circle->owner].name);
                modules_print_programs(table, idle);
                fprintf(modules_out, "\n");
            }
        }
    }
    const bool whole = !quiet && wanted + 1u == 1u << table->program_count;
    problems += modules_judge_calls(table, uses, whole, quiet);
    for (uint32_t f = 0u; whole && f < table->file_count; f += 1u)
    {
        if (!table->files[f].included && modules_asked(table, table->files[f].module))
        {
            problems += 1u;
            fprintf(modules_out, "%s: %s names this file, but no program there has it, so nothing checks it\n", table->files[f].path, table->path);
        }
    }
    for (uint32_t i = 0u; whole && i < table->owner_count; i += 1u)
    {
        if (!table->owners[i].used && modules_asked(table, table->owners[i].module) && !(table->as_is && table->owners[i].file != BUSTER_MODULES_NONE))
        {
            problems += 1u;
            fprintf(modules_out, "%s:%u: %s %s, or a later line takes it\n", table->path, table->owners[i].line, table->owners[i].file == BUSTER_MODULES_NONE ? "nobody uses a field" : "the file has no", table->owners[i].pattern);
        }
    }
    free(needed);
    if (!quiet)
    {
        uint32_t includes = 0u;
        uint32_t modules = 0u;
        problems += modules_judge_includes(table, &includes);
        problems += modules_judge_wholes(table);
        for (uint32_t m = 0u; m < table->module_count; m += 1u)
        {
            modules += modules_asked(table, m) ? 1u : 0u;
        }
        fprintf(modules_out, "modules: %u modules%s%s in %u programs: %u uses of another module's name by a file, %u of them against the order, %u lines #include between them, %u problems\n", modules,
                table->only != BUSTER_MODULES_NONE ? " of the area " : "", table->only != BUSTER_MODULES_NONE ? table->areas[table->only].name : "", table->program_count, uses->count, against, includes, problems);
    }
    return problems;
}

// The line of TABLE for a use against the order, or null.
static const ModulesCircle* modules_listed(const ModulesTable* table, const char* user, const char* owner, ModulesKind kind, const char* name)
{
    const ModulesCircle* found = NULL;
    for (uint32_t c = 0u; found == NULL && c < table->circle_count; c += 1u)
    {
        const ModulesCircle* const circle = &table->circles[c];
        const bool same = circle->kind == kind && strcmp(circle->name, name) == 0 && strcmp(table->modules[circle->user].name, user) == 0 && strcmp(table->modules[circle->owner].name, owner) == 0;
        found = same ? circle : NULL;
    }
    return found;
}

// The programs, as a mask, that a line has and the one before it, OLD, hadn't. Programs count by name, since the tables may have
// them in another order. One that the table before lacks may have what those have that its `like` line names, and without such a
// line nothing.
static uint32_t modules_spread(const ModulesTable* table, const ModulesCircle* circle, const ModulesTable* before, const ModulesCircle* old)
{
    uint32_t spread = 0u;
    for (uint32_t p = 0u; p < table->program_count; p += 1u)
    {
        const uint32_t same = modules_program(before, table->programs[p].name);
        bool had = same != BUSTER_MODULES_NONE && ((old->programs >> same) & 1u) != 0u;
        for (char** like = table->programs[p].like; same == BUSTER_MODULES_NONE && !had && like != NULL && *like != NULL; like += 1)
        {
            const uint32_t other = modules_program(before, *like);
            had = other != BUSTER_MODULES_NONE && ((old->programs >> other) & 1u) != 0u;
        }
        spread |= ((circle->programs >> p) & 1u) != 0u && !had ? 1u << p : 0u;
    }
    return spread;
}

static bool modules_reason_known(const ModulesTable* table, const char* text)
{
    bool found = false;
    for (uint32_t r = 0u; !found && r < table->reason_count; r += 1u)
    {
        found = strcmp(table->reasons[r].text, text) == 0;
    }
    return found;
}

// What the table allows and the one before it didn't. The list of circles may only get shorter. A hook may be new, or in more
// programs, for a reason that the table before doesn't have. Hooks may lead to or from an area that is new, but nowhere else
// that they didn't. Prints each such line, and how many of them are wrong.
static uint32_t modules_longer(const ModulesTable* table, const ModulesTable* before)
{
    uint32_t problems = 0u;
    for (uint32_t a = 0u; a < table->area_count * table->area_count; a += 1u)
    {
        const ModulesArea* const from = &table->areas[a / table->area_count];
        const uint32_t to = a % table->area_count;
        const uint32_t old_from = modules_area(before, from->name);
        const uint32_t old_to = modules_area(before, table->areas[to].name);
        const bool old = old_from != BUSTER_MODULES_NONE && old_to != BUSTER_MODULES_NONE;
        if (((from->hooks >> to) & 1u) != 0u && !(old && ((before->areas[old_from].hooks >> old_to) & 1u) != 0u))
        {
            problems += old ? 1u : 0u;
            fprintf(modules_out, "%s:%u: %s: hooks may lead from %s to %s\n", table->path, from->line, old ? "a new direction between areas that were there" : "a new area", from->name, table->areas[to].name);
        }
    }
    for (uint32_t c = 0u; c < table->circle_count; c += 1u)
    {
        const ModulesCircle* const circle = &table->circles[c];
        const char* const user = table->modules[circle->user].name;
        const char* const owner = table->modules[circle->owner].name;
        const char* const reason = table->reasons[circle->reason].text;
        // A hook that became a circle, or the reverse, is a new one: its modules' areas have changed, and with them the rule.
        const ModulesCircle* const line = modules_listed(before, user, owner, circle->kind, circle->name);
        const ModulesCircle* const old = line != NULL && line->hook == circle->hook ? line : NULL;
        const uint32_t more = old != NULL ? modules_spread(table, circle, before, old) : circle->programs;
        if (more != 0u)
        {
            const bool explained = circle->hook && !modules_reason_known(before, reason);
            problems += explained ? 0u : 1u;
            fprintf(modules_out, "%s:%u: %s %s%s%s: %s uses the %s %s of %s, which it did not before in", table->path, circle->line, old == NULL ? "a new" : "a", circle->hook ? "hook" : "circle",
                    old != NULL ? " in more programs" : line == NULL ? "" : circle->hook ? " that was a circle" : " that was a hook", circle->hook && !explained ? " without a new reason" : "", user,
                    modules_kinds[circle->kind], circle->name, owner);
            modules_print_programs(table, more);
            fprintf(modules_out, "%s%s\n", explained ? ", because " : "", explained ? reason : "");
        }
    }
    return problems;
}

// The uses against the order as lines of the table, behind the reasons that it gives them. Those that it lacks come last, circles
// before hooks.
static void modules_print_circles(const ModulesTable* table, const ModulesUses* uses)
{
    for (uint32_t pass = 0u; pass < 2u * (table->reason_count + 1u); pass += 1u)
    {
        const uint32_t reason = pass / 2u;
        const bool hook = pass % 2u != 0u;
        bool begun = reason == table->reason_count;
        for (uint32_t i = 0u; i < uses->count;)
        {
            const ModulesUse* const use = &uses->items[i];
            const char* const user = table->modules[use->user].name;
            const char* const owner = table->modules[use->owner].name;
            const bool crosses = table->modules[use->user].area != table->modules[use->owner].area;
            const ModulesCircle* const listed = modules_listed(table, user, owner, use->kind, use->name);
            uint32_t programs = 0u;
            uint32_t end = i;
            while (end < uses->count && modules_use_name(use, &uses->items[end]) == 0)
            {
                programs |= uses->items[end].programs;
                end += 1u;
            }
            if (!modules_ordered(table, use->user, use->owner) && crosses == hook && (listed != NULL ? listed->reason : table->reason_count) == reason)
            {
                if (!begun)
                {
                    fprintf(modules_out, "because %s\n", table->reasons[reason].text);
                    begun = true;
                }
                fprintf(modules_out, "%-6s %-10s %-10s %-10s %s", hook ? "hook" : "circle", user, owner, modules_kinds[use->kind], use->name);
                modules_print_programs(table, programs);
                fprintf(modules_out, "\n");
            }
            i = end;
        }
    }
}

// What a module offers: each name that another module uses, by kind, with its file, its users and the programs that have such
// a use. A name counts once, so the sum over the owners and the sum over the files are of the same names.
static void modules_print_offers(const ModulesTable* table, const ModulesUses* uses)
{
    uint32_t* const by_file = calloc(table->file_count, sizeof(uint32_t));
    uint32_t* const by_owner = calloc(table->module_count, sizeof(uint32_t));
    ModulesUse* const sorted = malloc((size_t)(uses->count + 1u) * sizeof(ModulesUse));
    uint32_t names = 0u;
    memcpy(sorted, uses->items, uses->count * sizeof(ModulesUse));
    qsort(sorted, uses->count, sizeof(ModulesUse), modules_offer_order);
    for (uint32_t i = 0u; i < uses->count;)
    {
        const ModulesUse* const offer = &sorted[i];
        if (i == 0u || sorted[i - 1u].owner != offer->owner)
        {
            fprintf(modules_out, "\n%s\n", table->modules[offer->owner].name);
        }
        fprintf(modules_out, "  %s %s, %s:", modules_kinds[offer->kind], offer->name, table->files[offer->file].path);
        uint32_t programs = 0u;
        uint32_t end = i;
        while (end < uses->count && sorted[end].owner == offer->owner && sorted[end].kind == offer->kind && strcmp(sorted[end].name, offer->name) == 0)
        {
            if (end == i || sorted[end].user != sorted[end - 1u].user)
            {
                fprintf(modules_out, " %s", table->modules[sorted[end].user].name);
            }
            programs |= sorted[end].programs;
            end += 1u;
        }
        fprintf(modules_out, ";");
        modules_print_programs(table, programs);
        fprintf(modules_out, "\n");
        by_file[offer->file] += 1u;
        by_owner[offer->owner] += 1u;
        names += 1u;
        i = end;
    }
    uint32_t files_sum = 0u;
    uint32_t owners_sum = 0u;
    fprintf(modules_out, "\nNames by the file where they stand:\n");
    for (uint32_t f = 0u; f < table->file_count; f += 1u)
    {
        files_sum += by_file[f];
        if (by_file[f] != 0u)
        {
            fprintf(modules_out, "  %5u %s\n", by_file[f], table->files[f].path);
        }
    }
    fprintf(modules_out, "Names by the module that owns them:\n");
    for (uint32_t m = 0u; m < table->module_count; m += 1u)
    {
        owners_sum += by_owner[m];
        if (by_owner[m] != 0u)
        {
            fprintf(modules_out, "  %5u %s\n", by_owner[m], table->modules[m].name);
        }
    }
    fprintf(modules_out, "%u names, %u by file, %u by owner\n", names, files_sum, owners_sum);
    free(sorted);
    free(by_owner);
    free(by_file);
}

static void modules_print_uses(const ModulesTable* table, const ModulesUses* uses)
{
    for (uint32_t i = 0u; i < uses->count; i += 1u)
    {
        const ModulesUse* const use = &uses->items[i];
        fprintf(modules_out, "%s %s %s %s %s %s:%u", modules_ordered(table, use->user, use->owner) ? "use" : "circle", table->modules[use->user].name, table->modules[use->owner].name,
               modules_kinds[use->kind], use->name, table->files[use->user_file].path, use->line);
        fprintf(modules_out, " %s", use->item);
        modules_print_programs(table, use->programs);
        fprintf(modules_out, "\n");
    }
}

// What each module offers, by kind, who uses it, and what it uses against the order.
static void modules_print_summary(const ModulesTable* table, const ModulesUses* uses)
{
    const ModulesUse* previous = NULL;
    uint32_t(*const offers)[MODULES_KINDS] = calloc(table->module_count, sizeof(*offers));
    uint32_t* const pairs = calloc((size_t)table->module_count * table->module_count, sizeof(uint32_t));
    // A name counts once for its owner, whoever uses it: sorted by owner, kind and name.
    ModulesUse* const sorted = malloc((size_t)(uses->count + 1u) * sizeof(ModulesUse));
    memcpy(sorted, uses->items, uses->count * sizeof(ModulesUse));
    for (uint32_t i = 0u; i < uses->count; i += 1u)
    {
        if (previous == NULL || modules_use_name(previous, &uses->items[i]) != 0)
        {
            pairs[uses->items[i].user * table->module_count + uses->items[i].owner] += 1u;
        }
        previous = &uses->items[i];
        sorted[i].user = 0u;
        sorted[i].user_file = 0u;
        sorted[i].line = 0u;
    }
    qsort(sorted, uses->count, sizeof(ModulesUse), modules_use_order);
    for (uint32_t i = 0u; i < uses->count; i += 1u)
    {
        offers[sorted[i].owner][sorted[i].kind] += i == 0u || modules_use_name(&sorted[i - 1u], &sorted[i]) != 0 ? 1u : 0u;
    }
    fprintf(modules_out, "| Module | Functions | Inline | Types | Fields | Enumerators | Macros | Tables | Used by |\n| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | --- |\n");
    for (uint32_t m = 0u; m < table->module_count; m += 1u)
    {
        fprintf(modules_out, "| `%s` |", table->modules[m].name);
        for (uint32_t k = 0u; k < MODULES_KINDS; k += 1u)
        {
            fprintf(modules_out, " %u |", offers[m][k]);
        }
        for (uint32_t u = 0u; u < table->module_count; u += 1u)
        {
            const uint32_t names = pairs[u * table->module_count + m];
            if (names != 0u)
            {
                fprintf(modules_out, modules_ordered(table, u, m) ? " %s %u" : " **%s %u**", table->modules[u].name, names);
            }
        }
        fprintf(modules_out, " |\n");
    }
    free(sorted);
    free(pairs);
    free(offers);
}

static int modules_field_order(const void* a, const void* b)
{
    const ModulesUse* const x = a;
    const ModulesUse* const y = b;
    const int name = strcmp(x->name, y->name);
    return name != 0 ? name : x->user < y->user ? -1 : x->user > y->user ? 1 : 0;
}

// The fields of a structure, each with its owner, the modules that write it and those that only read it.
static void modules_print_state(const ModulesTable* table, const ModulesUses* uses, const char* record)
{
    const size_t length = strlen(record);
    ModulesUse* const fields = malloc((size_t)(uses->count + 1u) * sizeof(ModulesUse));
    uint32_t count = 0u;
    for (uint32_t i = 0u; i < uses->count; i += 1u)
    {
        const ModulesUse* const use = &uses->items[i];
        if (use->kind == MODULES_FIELD && strncmp(use->name, record, length) == 0 && use->name[length] == '.')
        {
            fields[count] = *use;
            count += 1u;
        }
    }
    if (count == 0u)
    {
        modules_die("no program uses a field of a structure %s", record);
    }
    qsort(fields, count, sizeof(ModulesUse), modules_field_order);
    for (uint32_t i = 0u; i < count;)
    {
        uint32_t end = i;
        fprintf(modules_out, "%s %s", fields[i].name, table->modules[fields[i].owner].name);
        while (end < count && strcmp(fields[end].name, fields[i].name) == 0)
        {
            end += 1u;
        }
        for (uint32_t writes = 0u; writes < 2u; writes += 1u)
        {
            fputs(writes == 0u ? " writes:" : " reads:", modules_out);
            for (uint32_t k = i; k < end;)
            {
                bool wrote = false;
                uint32_t next = k;
                while (next < end && fields[next].user == fields[k].user)
                {
                    wrote = wrote || fields[next].writes;
                    next += 1u;
                }
                if (wrote == (writes == 0u))
                {
                    fprintf(modules_out, " %s", table->modules[fields[k].user].name);
                }
                k = next;
            }
        }
        fprintf(modules_out, "\n");
        i = end;
    }
    free(fields);
}

// ---------------------------------------------------------------------------
// Planted uses
// ---------------------------------------------------------------------------

// What the proofs of all programs tried, in memory that their processes share: a proof that tried nothing has no failure.
typedef struct ModulesTried ModulesTried;
struct ModulesTried
{
    uint32_t planted[2][MODULES_KINDS]; // against the order, and as allowed
    uint32_t swapped;
    uint32_t renamed[MODULES_KINDS];
};

static ModulesTried modules_tried_here;
static ModulesTried* modules_tried = &modules_tried_here;

// A changed file, in memory.
typedef struct ModulesChange ModulesChange;
struct ModulesChange
{
    uint32_t file;
    char* text;
};

typedef struct ModulesRandom ModulesRandom;
struct ModulesRandom
{
    uint64_t state;
};

static uint32_t modules_random(ModulesRandom* random, uint32_t below)
{
    random->state ^= random->state << 13;
    random->state ^= random->state >> 7;
    random->state ^= random->state << 17;
    return below != 0u ? (uint32_t)((random->state >> 11) % below) : 0u;
}

// Changed files as clang takes them.
static struct CXUnsavedFile* modules_unsaved(const ModulesTable* table, const ModulesChange* changes, uint32_t count)
{
    struct CXUnsavedFile* const unsaved = calloc((size_t)count + 1u, sizeof(struct CXUnsavedFile));
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        unsaved[i] = (struct CXUnsavedFile){ .Filename = table->files[changes[i].file].path, .Contents = changes[i].text, .Length = strlen(changes[i].text) };
    }
    return unsaved;
}

// One name that a module may use or not, planted into a definition of that module.
typedef struct ModulesPlant ModulesPlant;
struct ModulesPlant
{
    uint32_t user;
    uint32_t owner;
    uint32_t offer; // the use of the name that it was found by
    uint32_t file;  // where it is planted: behind LINE of the file as it is
    uint32_t line;
    uint32_t begin; // the lines that it has in the changed file
    uint32_t end;
    ModulesKind kind;
    bool forbidden;
    bool text;      // a macro in the text of another one, and else expanded or tested
    bool broken;    // clang has an error there: the name can't be seen from there
    bool found;
};

// The planted lines. Each says something true about the name and makes no code.
static char* modules_plant_text(const ModulesTree* tree, const ModulesPlant* plant, uint32_t number)
{
    const char* const name = tree->uses[plant->offer].name;
    char* text = NULL;
    switch (plant->kind)
    {
        case MODULES_FUNCTION:
        case MODULES_INLINE:
        case MODULES_TABLE:
            text = modules_text("_Static_assert(sizeof(&%s) != 0u, \"planted\");\n", name);
            break;
        case MODULES_TYPE:
            text = modules_text("_Static_assert(sizeof(%s*) != 0u, \"planted\");\n", name);
            break;
        case MODULES_FIELD:
        {
            const char* const dot = strchr(name, '.');
            text = modules_text("_Static_assert(sizeof(((%.*s*)0)->%s) != 0u, \"planted\");\n", (int)(dot - name), name, dot + 1);
            break;
        }
        case MODULES_ENUMERATOR:
            text = modules_text("_Static_assert((int)%s == (int)%s, \"planted\");\n", name, name);
            break;
        default:
            text = plant->text ? modules_text("#define MODULES_PLANTED_%u %s\n#undef MODULES_PLANTED_%u\n", number, name, number) : modules_text("#ifndef %s\n#error planted\n#endif\n", name);
            break;
    }
    return text;
}

static int modules_plant_order(const void* a, const void* b)
{
    const ModulesPlant* const x = *(const ModulesPlant* const*)a;
    const ModulesPlant* const y = *(const ModulesPlant* const*)b;
    return x->file < y->file ? -1 : x->file > y->file ? 1 : x->line < y->line ? -1 : x->line > y->line ? 1 : x < y ? -1 : x > y ? 1 : 0;
}

// The files with all plants that aren't broken in them.
static ModulesChange* modules_plant_files(const ModulesTable* table, const ModulesTree* tree, ModulesPlant* plants, uint32_t count, uint32_t* change_count)
{
    ModulesPlant** const sorted = calloc((size_t)count + 1u, sizeof(ModulesPlant*));
    ModulesChange* const changes = calloc((size_t)table->file_count + 1u, sizeof(ModulesChange));
    uint32_t kept = 0u;
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        plants[i].begin = 0u;
        plants[i].end = 0u;
        if (!plants[i].broken)
        {
            sorted[kept] = &plants[i];
            kept += 1u;
        }
    }
    qsort(sorted, kept, sizeof(ModulesPlant*), modules_plant_order);
    *change_count = 0u;
    for (uint32_t i = 0u; i < kept;)
    {
        const uint32_t file = sorted[i]->file;
        char* const text = modules_read(table->files[file].path);
        char* changed = NULL;
        size_t length = 0u;
        FILE* const out = open_memstream(&changed, &length);
        uint32_t line = 0u;
        uint32_t written = 0u;
        for (const char* at = text; at != NULL && *at != '\0';)
        {
            const char* const end = strchr(at, '\n');
            const size_t bytes = end != NULL ? (size_t)(end - at) + 1u : strlen(at);
            fwrite(at, 1u, bytes, out);
            at += bytes;
            line += 1u;
            written += 1u;
            while (i < kept && sorted[i]->file == file && sorted[i]->line == line)
            {
                char* const planted = modules_plant_text(tree, sorted[i], (uint32_t)(sorted[i] - plants));
                fputs(planted, out);
                sorted[i]->begin = written + 1u;
                for (const char* c = planted; *c != '\0'; c += 1)
                {
                    written += *c == '\n' ? 1u : 0u;
                }
                sorted[i]->end = written;
                free(planted);
                i += 1u;
            }
        }
        fclose(out);
        free(text);
        if (i < kept && sorted[i]->file == file)
        {
            modules_die("%s has no line %u", table->files[file].path, sorted[i]->line);
        }
        changes[*change_count] = (ModulesChange){ .file = file, .text = changed };
        *change_count += 1u;
    }
    free(sorted);
    return changes;
}

// Parses the program with the plants and marks those that clang has an error at. How many errors it had.
static uint32_t modules_plant_try(const ModulesTable* table, const char* root, uint32_t program, const ModulesTree* tree, ModulesPlant* plants, uint32_t count)
{
    uint32_t change_count = 0u;
    ModulesChange* const changes = modules_plant_files(table, tree, plants, count, &change_count);
    struct CXUnsavedFile* const unsaved = modules_unsaved(table, changes, change_count);
    const CXIndex index = clang_createIndex(0, 0);
    const CXTranslationUnit unit = modules_parse(index, &table->programs[program], unsaved, change_count);
    ModulesWalk walk = { .table = table, .unit = unit, .root = root, .root_length = strlen(root), .last_place = BUSTER_MODULES_NONE };
    uint32_t errors = 0u;
    for (unsigned d = 0u; d < clang_getNumDiagnostics(unit); d += 1u)
    {
        const CXDiagnostic diagnostic = clang_getDiagnostic(unit, d);
        if (clang_getDiagnosticSeverity(diagnostic) >= CXDiagnostic_Error)
        {
            CXFile from = NULL;
            unsigned line = 0u;
            clang_getExpansionLocation(clang_getDiagnosticLocation(diagnostic), &from, &line, NULL, NULL);
            const uint32_t file = modules_file(&walk, from);
            bool known = false;
            for (uint32_t i = 0u; i < count; i += 1u)
            {
                const bool at = plants[i].file == file && plants[i].begin <= line && plants[i].end >= line;
                plants[i].broken = plants[i].broken || at;
                known = known || at;
            }
            errors += 1u;
            if (!known)
            {
                modules_die("%s: an error that no planted use has: %s", table->programs[program].name, modules_string(clang_formatDiagnostic(diagnostic, clang_defaultDiagnosticDisplayOptions())));
            }
        }
        clang_disposeDiagnostic(diagnostic);
    }
    clang_disposeTranslationUnit(unit);
    clang_disposeIndex(index);
    free(unsaved);
    for (uint32_t i = 0u; i < change_count; i += 1u)
    {
        free(changes[i].text);
    }
    free(changes);
    return errors;
}

// The names of a program that are used against the order and that the table doesn't list, once each.
static uint32_t modules_unlisted(const ModulesTable* table, const ModulesTree* tree, uint32_t program, ModulesUse** list)
{
    ModulesUses uses = { 0 };
    uint32_t kept = 0u;
    modules_take(table, &uses, tree, program, false);
    modules_join(&uses);
    for (uint32_t i = 0u; i < uses.count; i += 1u)
    {
        const ModulesUse* const use = &uses.items[i];
        const ModulesCircle* const circle = modules_listed(table, table->modules[use->user].name, table->modules[use->owner].name, use->kind, use->name);
        const bool allowed = modules_ordered(table, use->user, use->owner) || (circle != NULL && ((circle->programs >> program) & 1u) != 0u);
        if (!allowed && (kept == 0u || modules_use_name(&uses.items[kept - 1u], use) != 0))
        {
            uses.items[kept] = *use;
            kept += 1u;
        }
    }
    *list = uses.items;
    return kept;
}

// Whether USER already uses the name in this program.
static bool modules_uses_name(const ModulesTree* tree, const uint32_t* users, uint32_t user, const ModulesPlace* offer)
{
    bool found = false;
    for (uint32_t i = 0u; !found && i < tree->use_count; i += 1u)
    {
        found = users[i] == user && tree->uses[i].kind == offer->kind && strcmp(tree->uses[i].name, offer->name) == 0;
    }
    return found;
}

// What stays the same while a program is planted: whose each use is, and where each name is declared first.
typedef struct ModulesField ModulesField;
struct ModulesField
{
    const ModulesTable* table;
    const char* root;
    uint32_t program;
    const ModulesTree* tree;
    uint32_t* users;  // the module of each use's place
    uint32_t* owners; // and of its name
    uint32_t* offers; // one use of each name
    uint32_t offer_count;
    uint32_t* seen;   // for each offer the order of its first declaration
    uint32_t* homes;  // the module of each definition
    ModulesPlace* names; // every name that a module defines, used or not, by what a use of it would say of its definition
    uint32_t name_count;
};

static const ModulesTree* modules_sort_tree;

static int modules_offers_order(const void* a, const void* b)
{
    const ModulesPlace* const x = &modules_sort_tree->uses[*(const uint32_t*)a];
    const ModulesPlace* const y = &modules_sort_tree->uses[*(const uint32_t*)b];
    const int name = strcmp(x->name, y->name);
    return name != 0 ? name : x->kind < y->kind ? -1 : x->kind > y->kind ? 1 : 0;
}

static ModulesField modules_field(const ModulesTable* table, const char* root, uint32_t program, const ModulesTree* tree)
{
    ModulesField field = { .table = table, .root = root, .program = program, .tree = tree };
    field.users = calloc((size_t)tree->use_count + 1u, sizeof(uint32_t));
    field.owners = calloc((size_t)tree->use_count + 1u, sizeof(uint32_t));
    field.offers = calloc((size_t)tree->use_count + 1u, sizeof(uint32_t));
    field.homes = calloc((size_t)tree->item_count + 1u, sizeof(uint32_t));
    for (uint32_t i = 0u; i < tree->use_count; i += 1u)
    {
        field.users[i] = modules_module(table, tree, tree->uses[i].file, tree->uses[i].item);
        field.owners[i] = modules_owner(table, tree, &tree->uses[i]);
        field.offers[i] = i;
    }
    for (uint32_t i = 0u; i < tree->item_count; i += 1u)
    {
        field.homes[i] = modules_module(table, tree, tree->items[i].file, i);
    }
    modules_sort_tree = tree;
    qsort(field.offers, tree->use_count, sizeof(uint32_t), modules_offers_order);
    for (uint32_t i = 0u; i < tree->use_count; i += 1u)
    {
        if (i == 0u || modules_offers_order(&field.offers[field.offer_count - 1u], &field.offers[i]) != 0)
        {
            field.offers[field.offer_count] = field.offers[i];
            field.offer_count += 1u;
        }
    }
    // The definitions, and the fields and enumerators inside them.
    field.names = calloc((size_t)tree->item_count + tree->member_count + 1u, sizeof(ModulesPlace));
    for (uint32_t i = 0u; i < tree->item_count; i += 1u)
    {
        if (field.homes[i] != BUSTER_MODULES_NONE && tree->items[i].place != 0u)
        {
            field.names[field.name_count] = (ModulesPlace){ .target = tree->items[i].file, .target_line = tree->items[i].place, .target_item = i, .kind = tree->items[i].kind, .name = tree->items[i].name };
            field.name_count += 1u;
        }
    }
    for (uint32_t i = 0u; i < tree->member_count; i += 1u)
    {
        field.names[field.name_count] = tree->members[i];
        field.name_count += 1u;
    }
    field.seen = calloc((size_t)field.offer_count + 1u, sizeof(uint32_t));
    for (uint32_t o = 0u; o < field.offer_count; o += 1u)
    {
        const ModulesPlace* const offer = &tree->uses[field.offers[o]];
        field.seen[o] = UINT32_MAX;
        for (uint32_t i = 0u; offer->target_item != BUSTER_MODULES_NONE && i < tree->item_count; i += 1u)
        {
            const bool same = tree->items[i].kind != MODULES_MACRO && strcmp(tree->items[i].name, tree->items[offer->target_item].name) == 0;
            field.seen[o] = same && tree->items[i].order < field.seen[o] ? tree->items[i].order : field.seen[o];
        }
    }
    return field;
}

// Whether a line of a file as it is ends as ENDING: the whole line, if WHOLE says so.
static bool modules_line_ends(const ModulesTable* table, uint32_t file, uint32_t number, const char* ending, bool whole)
{
    static char* texts[1024];
    if (file < 1024u && texts[file] == NULL)
    {
        texts[file] = modules_read(table->files[file].path);
    }
    const char* at = file < 1024u ? texts[file] : NULL;
    for (uint32_t line = 1u; at != NULL && line < number; line += 1u)
    {
        at = strchr(at, '\n');
        at = at != NULL ? at + 1 : NULL;
    }
    const size_t bytes = at != NULL ? strcspn(at, "\n") : 0u;
    const size_t end = strlen(ending);
    return bytes >= end && (!whole || bytes == end) && strncmp(at + bytes - end, ending, end) == 0;
}

// A definition of MODULE to plant into, and the line behind which: before a function's last line, or behind anything else.
static uint32_t modules_plant_place(const ModulesField* field, ModulesRandom* random, uint32_t module, uint32_t* line)
{
    const ModulesTree* const tree = field->tree;
    uint32_t place = BUSTER_MODULES_NONE;
    for (uint32_t round = 0u; place == BUSTER_MODULES_NONE && round < 2u; round += 1u)
    {
        uint32_t fitting = 0u;
        for (uint32_t i = 0u; i < tree->item_count; i += 1u)
        {
            const ModulesItem* const item = &tree->items[i];
            const bool function = (item->kind == MODULES_FUNCTION || item->kind == MODULES_INLINE) && item->last > item->place + 1u;
            // Behind a definition only in a file of the module's own, since a macro there belongs to the file.
            const bool other = item->kind != MODULES_MACRO && field->table->files[item->file].module == module;
            if (field->homes[i] == module && (round == 0u ? function : other) && modules_line_ends(field->table, item->file, item->last, round == 0u ? "}" : ";", round == 0u))
            {
                fitting += 1u;
                place = modules_random(random, fitting) == 0u ? i : place;
            }
        }
        if (place != BUSTER_MODULES_NONE)
        {
            *line = round == 0u ? tree->items[place].last - 1u : tree->items[place].last;
        }
    }
    return place;
}

// Plants COUNT forbidden and COUNT allowed uses for each module of the program and each kind, all at once, and compares what
// the walk finds with what was planted. Names that can't be seen where they are planted are given up and others are drawn.
static uint32_t modules_plant(const ModulesField* field, ModulesRandom* random, uint32_t count)
{
    const ModulesTable* const table = field->table;
    const ModulesTree* const tree = field->tree;
    const char* const root = field->root;
    const uint32_t program = field->program;
    ModulesPlant* plants = NULL;
    uint32_t plant_count = 0u;
    uint32_t plant_capacity = 0u;
    uint32_t failures = 0u;
    uint32_t blind = 0u;  // modules and kinds that can see no such name
    uint32_t planted[2][MODULES_KINDS] = { 0 };
    uint32_t* const open = calloc((size_t)table->module_count * MODULES_KINDS * 2u, sizeof(uint32_t));  // still to plant
    uint32_t* const tries = calloc((size_t)table->module_count * MODULES_KINDS * 2u, sizeof(uint32_t)); // rounds without one
    bool* const there = calloc(table->module_count, sizeof(bool));
    uint32_t modules = 0u;
    for (uint32_t i = 0u; i < tree->item_count; i += 1u)
    {
        if (field->homes[i] != BUSTER_MODULES_NONE && tree->items[i].kind != MODULES_MACRO && !there[field->homes[i]])
        {
            there[field->homes[i]] = true;
            modules += 1u;
        }
    }
    for (uint32_t i = 0u; i < table->module_count * MODULES_KINDS * 2u; i += 1u)
    {
        open[i] = there[i / (MODULES_KINDS * 2u)] ? count : 0u;
    }
    bool more = true;
    while (more)
    {
        more = false;
        const uint32_t first = plant_count;
        for (uint32_t slot = 0u; slot < table->module_count * MODULES_KINDS * 2u; slot += 1u)
        {
            const uint32_t user = slot / (MODULES_KINDS * 2u);
            const ModulesKind kind = (ModulesKind)(slot / 2u % MODULES_KINDS);
            const bool forbidden = slot % 2u == 0u;
            // The more often nothing was to be seen, the more names at once.
            for (uint32_t draw = 0u; open[slot] != 0u && draw < open[slot] * (1u + tries[slot] * 8u); draw += 1u)
            {
                uint32_t line = 0u;
                const uint32_t place = modules_plant_place(field, random, user, &line);
                uint32_t chosen = BUSTER_MODULES_NONE;
                uint32_t fitting = 0u;
                for (uint32_t o = 0u; place != BUSTER_MODULES_NONE && o < field->offer_count; o += 1u)
                {
                    const ModulesPlace* const offer = &tree->uses[field->offers[o]];
                    const uint32_t owner = field->owners[field->offers[o]];
                    const bool seen = kind == MODULES_MACRO || field->seen[o] < tree->items[place].order;
                    if (offer->kind == kind && owner != BUSTER_MODULES_NONE && owner != user && modules_ordered(table, user, owner) != forbidden && seen)
                    {
                        fitting += 1u;
                        chosen = modules_random(random, fitting) == 0u ? field->offers[o] : chosen;
                    }
                }
                // A field also names its structure. One that is allowed may not bring one along that isn't.
                bool good = chosen != BUSTER_MODULES_NONE && !(forbidden && modules_uses_name(tree, field->users, user, &tree->uses[chosen]));
                if (good && kind == MODULES_FIELD && !forbidden)
                {
                    const uint32_t structure = modules_module(table, tree, tree->uses[chosen].target, tree->uses[chosen].target_item);
                    good = structure == user || modules_ordered(table, user, structure);
                }
                if (good)
                {
                    plants = modules_grow(plants, &plant_capacity, plant_count + 1u, sizeof(ModulesPlant));
                    plants[plant_count] = (ModulesPlant){
                        .user = user,
                        .owner = field->owners[chosen],
                        .offer = chosen,
                        .file = tree->items[place].file,
                        .line = line,
                        .kind = kind,
                        .forbidden = forbidden,
                        .text = kind == MODULES_MACRO && modules_random(random, 2u) == 0u,
                    };
                    plant_count += 1u;
                }
            }
        }
        uint32_t errors = first != plant_count ? 1u : 0u;
        for (uint32_t round = 0u; errors != 0u && round < 16u; round += 1u)
        {
            errors = modules_plant_try(table, root, program, tree, plants, plant_count);
        }
        for (uint32_t slot = 0u; slot < table->module_count * MODULES_KINDS * 2u; slot += 1u)
        {
            const uint32_t before = open[slot];
            for (uint32_t i = first; i < plant_count; i += 1u)
            {
                const uint32_t own = plants[i].user * MODULES_KINDS * 2u + (uint32_t)plants[i].kind * 2u + (plants[i].forbidden ? 0u : 1u);
                if (own == slot && !plants[i].broken)
                {
                    plants[i].broken = open[slot] == 0u; // one too many
                    open[slot] -= open[slot] != 0u ? 1u : 0u;
                }
            }
            tries[slot] = open[slot] == before ? tries[slot] + 1u : 0u;
            if (open[slot] != 0u && tries[slot] == 4u)
            {
                blind += slot % 2u == 0u && open[slot] == count ? 1u : 0u;
                open[slot] = 0u;
            }
            more = more || open[slot] != 0u;
        }
    }
    // Now all that are left, at once.
    uint32_t change_count = 0u;
    ModulesChange* const changes = modules_plant_files(table, tree, plants, plant_count, &change_count);
    struct CXUnsavedFile* const unsaved = modules_unsaved(table, changes, change_count);
    FILE* answer = NULL;
    const pid_t planter = modules_start(table, root, program, unsaved, change_count, &answer);
    if (!modules_ended(planter))
    {
        modules_die("%s can't be read with what was planted", table->programs[program].name);
    }
    const ModulesTree after = modules_tree(table, program, answer);
    ModulesUse* unlisted = NULL;
    const uint32_t unlisted_count = modules_unlisted(table, &after, program, &unlisted);
    for (uint32_t u = 0u; u < unlisted_count; u += 1u)
    {
        bool expected = false;
        for (uint32_t i = 0u; i < plant_count; i += 1u)
        {
            const char* const name = tree->uses[plants[i].offer].name;
            const bool named = !plants[i].broken && plants[i].forbidden && plants[i].user == unlisted[u].user && plants[i].kind == unlisted[u].kind && strcmp(name, unlisted[u].name) == 0;
            const bool same = named && plants[i].owner == unlisted[u].owner;
            // Where the text of a macro names one that several modules define, the use counts for each of them.
            const bool also = named && plants[i].text;
            const bool structure = !plants[i].broken && plants[i].forbidden && plants[i].kind == MODULES_FIELD && plants[i].user == unlisted[u].user && unlisted[u].kind == MODULES_TYPE &&
                                   strlen(unlisted[u].name) == strcspn(name, ".") && strncmp(unlisted[u].name, name, strcspn(name, ".")) == 0;
            plants[i].found = plants[i].found || same;
            expected = expected || same || also || structure;
        }
        if (!expected)
        {
            failures += 1u;
            printf("%s: refused, but not planted: %s uses the %s %s of %s\n", table->programs[program].name, table->modules[unlisted[u].user].name, modules_kinds[unlisted[u].kind], unlisted[u].name,
                   table->modules[unlisted[u].owner].name);
        }
    }
    for (uint32_t i = 0u; i < plant_count; i += 1u)
    {
        ModulesPlant* const plant = &plants[i];
        for (uint32_t u = 0u; !plant->broken && !plant->forbidden && !plant->found && u < after.use_count; u += 1u)
        {
            const ModulesPlace* const use = &after.uses[u];
            plant->found = use->file == plant->file && use->line >= plant->begin && use->line <= plant->end && use->kind == plant->kind && strcmp(use->name, tree->uses[plant->offer].name) == 0;
        }
        if (!plant->broken)
        {
            planted[plant->forbidden ? 0u : 1u][plant->kind] += 1u;
            __atomic_fetch_add(&modules_tried->planted[plant->forbidden ? 0u : 1u][plant->kind], 1u, __ATOMIC_RELAXED);
            if (!plant->found)
            {
                failures += 1u;
                printf("%s: %s: %s uses the %s %s of %s, planted behind %s:%u\n", table->programs[program].name, plant->forbidden ? "not found" : "allowed, but not seen",
                       table->modules[plant->user].name, modules_kinds[plant->kind], tree->uses[plant->offer].name, table->modules[plant->owner].name, table->files[plant->file].path, plant->line);
            }
        }
    }
    printf("%s: %u modules", table->programs[program].name, modules);
    for (uint32_t forbidden = 0u; forbidden < 2u; forbidden += 1u)
    {
        printf(forbidden == 0u ? ", planted against the order:" : "; as allowed:");
        for (uint32_t k = 0u; k < MODULES_KINDS; k += 1u)
        {
            printf(" %u %s", planted[forbidden][k], modules_kinds[k]);
        }
    }
    printf("; %u failures (%u times a module sees no such name of a kind)\n", failures, blind);
    free(unlisted);
    free(there);
    free(tries);
    free(open);
    return failures;
}

// The text of FILE with each whole word FROM on the line NUMBER replaced by TO, or null if there is none. FIELD wants a `.` or
// a `->` before it.
static char* modules_replaced(const char* text, uint32_t number, const char* from, const char* to, bool field)
{
    char* changed = NULL;
    size_t length = 0u;
    FILE* const out = open_memstream(&changed, &length);
    const size_t bytes = strlen(from);
    const char* at = text;
    uint32_t line = 1u;
    bool any = false;
    while (*at != '\0')
    {
        const bool begins = line == number && strncmp(at, from, bytes) == 0 && (at == text || (at[-1] != '_' && !isalnum((unsigned char)at[-1])));
        const bool whole = begins && at[bytes] != '_' && !isalnum((unsigned char)at[bytes]);
        if (whole && (!field || (at != text && (at[-1] == '.' || (at[-1] == '>' && at[-2] == '-')))))
        {
            fputs(to, out);
            at += bytes;
            any = true;
        }
        else
        {
            line += *at == '\n' ? 1u : 0u;
            fputc(*at, out);
            at += 1;
        }
    }
    fclose(out);
    if (!any)
    {
        free(changed);
        changed = NULL;
    }
    return changed;
}

// Whether a line is a preprocessor's directive or goes on with one: the text of a macro, or a condition.
static bool modules_directive(const char* text, uint32_t number)
{
    bool directive = false;
    bool more = false; // the line before ended in a backslash
    uint32_t line = 1u;
    for (const char* at = text; at != NULL && line <= number; line += 1u)
    {
        const char* const end = strchr(at, '\n');
        const char* const first = at + strspn(at, " \t");
        directive = (more && directive) || *first == '#';
        more = end != NULL && end != at && end[-1] == '\\';
        at = end != NULL ? end + 1 : NULL;
    }
    return directive;
}

// Replaces a use by one of another name, so that no count of uses changes, and expects that name alone to be refused: COUNT
// times, with a field of the same structure, or an enumerator or a macro.
static uint32_t modules_swap(const ModulesField* field, ModulesRandom* random, uint32_t count)
{
    const ModulesTable* const table = field->table;
    const ModulesTree* const tree = field->tree;
    uint32_t swapped = 0u;
    uint32_t failures = 0u;
    modules_quiet = true; // many a name doesn't fit where another one stood
    for (uint32_t draw = 0u; swapped < count && draw < count * 400u && tree->use_count != 0u; draw += 1u)
    {
        const uint32_t u = modules_random(random, tree->use_count);
        const ModulesPlace* const use = &tree->uses[u];
        const uint32_t user = field->users[u];
        const char* const dot = strchr(use->name, '.');
        const size_t record = dot != NULL ? (size_t)(dot - use->name) + 1u : 0u;
        const bool kind = use->kind == MODULES_FIELD || use->kind == MODULES_ENUMERATOR || use->kind == MODULES_MACRO;
        uint32_t chosen = BUSTER_MODULES_NONE;
        uint32_t fitting = 0u;
        for (uint32_t o = 0u; kind && user != BUSTER_MODULES_NONE && use->item != BUSTER_MODULES_NONE && o < field->offer_count; o += 1u)
        {
            const ModulesPlace* const other = &tree->uses[field->offers[o]];
            const uint32_t owner = field->owners[field->offers[o]];
            const bool seen = other->kind == MODULES_MACRO || field->seen[o] < tree->items[use->item].order;
            if (other->kind == use->kind && strncmp(other->name, use->name, record) == 0 && owner != BUSTER_MODULES_NONE && owner != user && !modules_ordered(table, user, owner) && seen)
            {
                fitting += 1u;
                chosen = modules_random(random, fitting) == 0u ? field->offers[o] : chosen;
            }
        }
        if (chosen != BUSTER_MODULES_NONE && !modules_uses_name(tree, field->users, user, &tree->uses[chosen]))
        {
            const char* const to = tree->uses[chosen].name + record;
            char* const text = modules_read(table->files[use->file].path);
            // In a directive a name that isn't defined there is no use, and no error.
            char* const changed = modules_directive(text, use->line) ? NULL : modules_replaced(text, use->line, use->name + record, to, record != 0u);
            struct CXUnsavedFile unsaved = { .Filename = table->files[use->file].path, .Contents = changed, .Length = changed != NULL ? strlen(changed) : 0u };
            FILE* from = NULL;
            const pid_t child = changed != NULL ? modules_start(table, field->root, field->program, &unsaved, 1u, &from) : -1;
            if (child > 0 && modules_ended(child))
            {
                const ModulesTree after = modules_tree(table, field->program, from);
                ModulesUse* unlisted = NULL;
                const uint32_t found = modules_unlisted(table, &after, field->program, &unlisted);
                const bool good = found == 1u && unlisted[0].user == user && unlisted[0].kind == use->kind && strcmp(unlisted[0].name, tree->uses[chosen].name) == 0;
                swapped += 1u;
                __atomic_fetch_add(&modules_tried->swapped, 1u, __ATOMIC_RELAXED);
                failures += good ? 0u : 1u;
                printf("%s: %s: %s:%u has %s for %s in %s, %u refused\n", table->programs[field->program].name, good ? "found" : "NOT FOUND", table->files[use->file].path, use->line, tree->uses[chosen].name,
                       use->name, table->modules[user].name, found);
                free(unlisted);
            }
            if (from != NULL)
            {
                fclose(from);
            }
            free(changed);
            free(text);
        }
    }
    modules_quiet = false;
    printf("%s: %u uses swapped for others, %u not found\n", table->programs[field->program].name, swapped, failures);
    return failures;
}

// ---------------------------------------------------------------------------
// The oracle
// ---------------------------------------------------------------------------

typedef struct ModulesSpot ModulesSpot;
struct ModulesSpot
{
    uint32_t file;
    uint32_t line;
    uint32_t item;
    bool matched;
};

// Whether a line names a type by its tag: clang then makes a new type and has no error.
static bool modules_by_tag(const char* text, uint32_t number, const char* name)
{
    bool found = false;
    static const char* const tags[] = { "struct ", "union ", "enum " };
    for (uint32_t t = 0u; !found && t < 3u; t += 1u)
    {
        char* const tagged = modules_text("%s%s", tags[t], name);
        char* const changed = modules_replaced(text, number, tagged, "", false);
        found = changed != NULL;
        free(changed);
        free(tagged);
    }
    return found;
}

// Whether two lines stand in one statement: no ; or brace between their beginnings, but for comments.
static bool modules_one_statement(const char* text, uint32_t first, uint32_t last)
{
    bool one = true;
    uint32_t line = 1u;
    for (const char* at = text; one && *at != '\0' && line < last; at += 1)
    {
        if (at[0] == '/' && at[1] == '/')
        {
            at += strcspn(at, "\n");
        }
        one = line < first || strchr(";{}", *at) == NULL || *at == '\0';
        line += *at == '\n' ? 1u : 0u;
        at -= *at == '\0' ? 1 : 0;
    }
    return one;
}

// Whether clang skips line LAST after an error on line FIRST, on which the macro WORD is alone, as one with a _Pragma for the
// loop behind it is. Without the macro its name has no ; so clang goes on behind the next one, or at the block's end, and looks
// at nothing before that: brackets, whole loops among them, are one piece.
static bool modules_skipped(const char* text, uint32_t first, uint32_t last, const char* word)
{
    uint32_t line = 1u;
    uint32_t depth = 0u;
    bool alone = false;
    bool ended = false;
    for (const char* at = text; *at != '\0' && line < last && !ended; at += 1)
    {
        if (line == first && (at == text || at[-1] == '\n'))
        {
            const char* const name = at + strspn(at, " \t");
            alone = strncmp(name, word, strlen(word)) == 0 && name[strlen(word)] == '\n';
        }
        if (at[0] == '/' && at[1] == '/')
        {
            at += strcspn(at, "\n");
        }
        const bool behind = line > first && *at != '\0';
        const bool opens = behind && strchr("({[", *at) != NULL;
        const bool closes = behind && strchr(")}]", *at) != NULL;
        ended = depth == 0u && (closes || (behind && *at == ';'));
        depth = opens ? depth + 1u : closes && depth != 0u ? depth - 1u : depth;
        line += *at == '\n' ? 1u : 0u;
        at -= *at == '\0' ? 1 : 0;
    }
    return alone && !ended;
}

// A function to look for in the files that the table doesn't have, or an enumerator anywhere.
typedef struct ModulesLook ModulesLook;
struct ModulesLook
{
    ModulesWalk* walk;
    const char* word;
    bool found;
};

static enum CXChildVisitResult modules_look(CXCursor cursor, CXCursor parent, CXClientData data)
{
    ModulesLook* const look = data;
    char* const name = modules_string(clang_getCursorSpelling(cursor));
    unsigned line = 0u;
    (void)parent;
    const enum CXCursorKind kind = clang_getCursorKind(cursor);
    const bool same = strcmp(name, look->word) == 0;
    look->found = look->found || (same && (kind == CXCursor_EnumConstantDecl || (kind == CXCursor_FunctionDecl && modules_place(look->walk, cursor, &line) == BUSTER_MODULES_NONE)));
    free(name);
    return look->found ? CXChildVisit_Break : kind == CXCursor_EnumDecl ? CXChildVisit_Recurse : CXChildVisit_Continue;
}

// Whether a line of the lines FIRST to LAST of FILE expands MACRO: names it, or another one whose text does, DEPTH times over.
static bool modules_expands(const ModulesTree* tree, uint32_t file, uint32_t first, uint32_t last, const char* macro, uint32_t depth)
{
    bool found = false;
    for (uint32_t u = 0u; !found && u < tree->use_count; u += 1u)
    {
        const ModulesPlace* const use = &tree->uses[u];
        if (use->kind == MODULES_MACRO && use->file == file && use->line >= first && use->line <= last)
        {
            const ModulesItem* const item = use->target_item != BUSTER_MODULES_NONE ? &tree->items[use->target_item] : NULL;
            found = strcmp(use->name, macro) == 0 || (depth != 0u && item != NULL && modules_expands(tree, item->file, item->first, item->last, macro, depth - 1u));
        }
    }
    return found;
}

// Renames one name where it is declared and compares the places of clang's errors about it with the uses that the walk found.
// Each error must be at a use, but for those that only say that a type has no definition, which its tag gets elsewhere. Where ##
// makes a macro's name in the text of another macro, the use is in that text and the error where that macro is expanded. A use
// without an error is explained if it stands in a directive or names a type by its tag; behind another error in the same
// statement or table, or where clang skips after it; if the name is a macro and something else takes its place, a function of
// the C library or the enumerator that the name becomes in an enumeration; or if ## makes the name where it is declared.
static uint32_t modules_rename(const ModulesField* field, uint32_t offer)
{
    const ModulesTable* const table = field->table;
    const ModulesTree* const tree = field->tree;
    const ModulesPlace* const name = &field->names[offer];
    const char* const dot = strchr(name->name, '.');
    const char* const word = dot != NULL ? dot + 1 : name->name;
    char* const renamed = modules_text("%s_modules_renamed", word);
    ModulesChange* const changes = calloc((size_t)table->file_count + 1u, sizeof(ModulesChange));
    uint32_t change_count = 0u;
    ModulesSpot* spots = NULL;
    uint32_t spot_count = 0u;
    uint32_t spot_capacity = 0u;
    uint32_t failures = 0u;
    uint32_t errors = 0u;
    uint32_t explained = 0u;
    bool changed_any = false; // or else ## makes the name where it is declared, and it can't be renamed
    // The lines of its declarations.
    const bool member = name->kind == MODULES_FIELD || name->kind == MODULES_ENUMERATOR;
    for (uint32_t i = 0u; i < (member ? 1u : tree->item_count); i += 1u)
    {
        const ModulesItem* const item = &tree->items[i];
        const bool function = (name->kind == MODULES_FUNCTION || name->kind == MODULES_INLINE) && (item->kind == MODULES_FUNCTION || item->kind == MODULES_INLINE);
        if (member || (item->place != 0u && (item->kind == name->kind || function) && strcmp(item->name, word) == 0))
        {
            const uint32_t file = member ? name->target : item->file;
            const uint32_t line = member ? name->target_line : item->place;
            uint32_t c = 0u;
            while (c < change_count && changes[c].file != file)
            {
                c += 1u;
            }
            char* const text = c < change_count ? changes[c].text : modules_read(table->files[file].path);
            char* const changed = modules_replaced(text, line, word, renamed, false);
            changes[c] = (ModulesChange){ .file = file, .text = changed != NULL ? changed : text };
            change_count += c == change_count ? 1u : 0u;
            changed_any = changed_any || changed != NULL;
            if (changed != NULL)
            {
                free(text);
            }
            spots = modules_grow(spots, &spot_capacity, spot_count + 1u, sizeof(ModulesSpot));
            spots[spot_count] = (ModulesSpot){ .file = file, .line = line, .item = BUSTER_MODULES_NONE, .matched = true };
            spot_count += 1u;
        }
    }
    for (uint32_t u = 0u; u < tree->use_count; u += 1u)
    {
        const ModulesPlace* const use = &tree->uses[u];
        if (use->kind == name->kind && strcmp(use->name, name->name) == 0)
        {
            bool known = false;
            for (uint32_t s = 0u; !known && s < spot_count; s += 1u)
            {
                known = spots[s].file == use->file && spots[s].line == use->line;
            }
            if (!known)
            {
                spots = modules_grow(spots, &spot_capacity, spot_count + 1u, sizeof(ModulesSpot));
                spots[spot_count] = (ModulesSpot){ .file = use->file, .line = use->line, .item = use->item };
                spot_count += 1u;
            }
        }
    }
    struct CXUnsavedFile* const unsaved = modules_unsaved(table, changes, change_count);
    const CXIndex index = clang_createIndex(0, 0);
    ModulesProgram program = table->programs[field->program];
    static const char* const extra[] = { "-fno-spell-checking", "-Wundef", "-std=gnu2x" };
    for (uint32_t e = 0u; e < sizeof(extra) / sizeof(extra[0]) && program.flag_count < BUSTER_MODULES_FLAGS; e += 1u)
    {
        program.flags[program.flag_count] = (char*)extra[e];
        program.flag_count += 1u;
    }
    const CXTranslationUnit unit = modules_parse(index, &program, unsaved, change_count);
    ModulesWalk walk = { .table = table, .unit = unit, .root = field->root, .root_length = strlen(field->root), .last_place = BUSTER_MODULES_NONE };
    char* const quoted = modules_text("'%s'", word);
    for (unsigned d = 0u; d < clang_getNumDiagnostics(unit); d += 1u)
    {
        const CXDiagnostic diagnostic = clang_getDiagnostic(unit, d);
        char* const message = modules_string(clang_getDiagnosticSpelling(diagnostic));
        if (strstr(message, quoted) != NULL && strstr(message, "incomplete") == NULL)
        {
            const CXSourceLocation location = clang_getDiagnosticLocation(diagnostic);
            bool matched = false;
            bool inside = false;
            bool made = false; // by ##: such a name stands in no file
            uint32_t file = BUSTER_MODULES_NONE;
            unsigned line = 0u;
            for (uint32_t way = 0u; way < 2u; way += 1u)
            {
                CXFile from = NULL;
                unsigned at = 0u;
                if (way == 0u)
                {
                    clang_getSpellingLocation(location, &from, &at, NULL, NULL);
                    made = from == NULL && name->kind == MODULES_MACRO;
                }
                else
                {
                    clang_getExpansionLocation(location, &from, &at, NULL, NULL);
                }
                const uint32_t place = modules_file(&walk, from);
                if (place != BUSTER_MODULES_NONE && table->files[place].module != BUSTER_MODULES_NONE)
                {
                    inside = true;
                    file = place;
                    line = at;
                }
                for (uint32_t s = 0u; s < spot_count; s += 1u)
                {
                    const bool same = spots[s].file == place && spots[s].line == at;
                    spots[s].matched = spots[s].matched || same;
                    matched = matched || same;
                }
            }
            for (uint32_t s = 0u; made && inside && s < spot_count; s += 1u)
            {
                const ModulesItem* const item = spots[s].item != BUSTER_MODULES_NONE ? &tree->items[spots[s].item] : NULL;
                const bool same = item != NULL && item->kind == MODULES_MACRO && modules_expands(tree, file, line, line, item->name, 3u);
                matched = matched || same;
            }
            errors += inside ? 1u : 0u;
            if (inside && !matched)
            {
                failures += 1u;
                printf("  MISSED: %s %s at %s:%u: %s\n", modules_kinds[name->kind], name->name, table->files[file].path, line, message);
            }
        }
        free(message);
        clang_disposeDiagnostic(diagnostic);
    }
    ModulesLook look = { .walk = &walk, .word = word };
    if (name->kind == MODULES_MACRO)
    {
        clang_visitChildren(clang_getTranslationUnitCursor(unit), modules_look, &look);
    }
    for (uint32_t s = 0u; s < spot_count; s += 1u)
    {
        if (!spots[s].matched)
        {
            char* const text = modules_read(table->files[spots[s].file].path);
            bool known = !changed_any || look.found || modules_directive(text, spots[s].line) || modules_by_tag(text, spots[s].line, word);
            for (uint32_t e = 0u; !known && e < spot_count; e += 1u)
            {
                // Clang has one error for a statement, and skips the rest of an initializer.
                const uint32_t item = spots[s].item;
                const bool behind = spots[e].matched && spots[e].file == spots[s].file && spots[e].line < spots[s].line;
                const bool table_rest = behind && item != BUSTER_MODULES_NONE && spots[e].item == item && tree->items[item].kind == MODULES_TABLE;
                known = table_rest || (behind && (modules_one_statement(text, spots[e].line, spots[s].line) || modules_skipped(text, spots[e].line, spots[s].line, word)));
            }
            explained += known ? 1u : 0u;
            if (!known)
            {
                failures += 1u;
                printf("  NO ERROR: %s %s at %s:%u\n", modules_kinds[name->kind], name->name, table->files[spots[s].file].path, spots[s].line);
            }
            free(text);
        }
    }
    printf("%s: %s %s: %u errors, %u places, %u of them explained, %u unexplained\n", program.name, modules_kinds[name->kind], name->name, errors, spot_count, explained, failures);
    clang_disposeTranslationUnit(unit);
    clang_disposeIndex(index);
    return failures;
}

// Prints what a process has written, once it has ended: whether it had no difference. True for none.
static bool modules_answered(pid_t child, FILE* answer)
{
    const bool good = child == 0 || modules_ended(child);
    int byte = EOF;
    if (answer != NULL)
    {
        rewind(answer);
        while ((byte = fgetc(answer)) != EOF)
        {
            fputc(byte, stdout);
        }
        fclose(answer);
    }
    return good;
}

// COUNT names of each kind, or all of them if there are no more, renamed one at a time, four at once.
static uint32_t modules_oracle(const ModulesField* field, ModulesRandom* random, uint32_t count)
{
    uint32_t failures = 0u;
    uint32_t cases = 0u;
    pid_t children[4] = { 0 };
    FILE* answers[4] = { 0 };
    for (uint32_t kind = 0u; kind < MODULES_KINDS; kind += 1u)
    {
        uint32_t names = 0u;
        for (uint32_t o = 0u; o < field->name_count; o += 1u)
        {
            names += field->names[o].kind == (ModulesKind)kind && strstr(field->names[o].name, "unnamed") == NULL ? 1u : 0u;
        }
        // Each once if as many are wanted, or some at random.
        for (uint32_t n = 0u; n < (count < names ? count : names); n += 1u)
        {
            const uint32_t wanted = count < names ? modules_random(random, names) : n;
            uint32_t chosen = BUSTER_MODULES_NONE;
            uint32_t fitting = 0u;
            for (uint32_t o = 0u; o < field->name_count; o += 1u)
            {
                if (field->names[o].kind == (ModulesKind)kind && strstr(field->names[o].name, "unnamed") == NULL)
                {
                    chosen = fitting == wanted ? o : chosen;
                    fitting += 1u;
                }
            }
            if (chosen != BUSTER_MODULES_NONE)
            {
                __atomic_fetch_add(&modules_tried->renamed[kind], 1u, __ATOMIC_RELAXED);
                const uint32_t slot = cases % 4u;
                failures += modules_answered(children[slot], answers[slot]) ? 0u : 1u;
                answers[slot] = tmpfile();
                fflush(NULL);
                children[slot] = answers[slot] != NULL ? fork() : -1;
                if (children[slot] == 0)
                {
                    dup2(fileno(answers[slot]), STDOUT_FILENO);
                    const uint32_t wrong = modules_rename(field, chosen);
                    _exit(fflush(stdout) == 0 && wrong == 0u ? 0 : 1);
                }
                cases += 1u;
            }
        }
    }
    for (uint32_t i = 0u; i < 4u; i += 1u)
    {
        const uint32_t slot = (cases + i) % 4u;
        failures += modules_answered(children[slot], answers[slot]) ? 0u : 1u;
    }
    printf("%s: %u names renamed, %u with a difference\n", field->table->programs[field->program].name, cases, failures);
    return failures;
}

static uint32_t modules_prove_program(const ModulesTable* table, const char* root, uint32_t program, bool renames, uint32_t count, uint64_t seed)
{
    FILE* from = NULL;
    if (!modules_ended(modules_start(table, root, program, NULL, 0u, &from)))
    {
        modules_die("%s can't be read", table->programs[program].name);
    }
    const ModulesTree tree = modules_tree(table, program, from);
    const ModulesField field = modules_field(table, root, program, &tree);
    ModulesRandom random = { .state = seed * UINT64_C(0x9e3779b97f4a7c15) + program + 1u };
    uint32_t failures = 0u;
    if (renames)
    {
        failures = modules_oracle(&field, &random, count);
    }
    else
    {
        failures = modules_plant(&field, &random, count);
        failures += modules_swap(&field, &random, count);
    }
    fclose(from);
    return failures;
}

// Plants and swaps in the wanted programs, four at once, or renames in one after another, four names at once. A kind that
// was tried in none of them is a failure too: nothing is known about it then.
static uint32_t modules_prove(const ModulesTable* table, const char* root, bool renames, uint32_t count, uint64_t seed)
{
    modules_tried = mmap(NULL, sizeof(ModulesTried), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    if (modules_tried == MAP_FAILED)
    {
        modules_die("out of memory");
    }
    uint32_t failures = 0u;
    uint32_t started = 0u;
    pid_t children[4] = { 0 };
    FILE* answers[4] = { 0 };
    (void)modules_resources();
    for (uint32_t p = 0u; p < table->program_count; p += 1u)
    {
        if (table->programs[p].wanted && renames)
        {
            failures += modules_prove_program(table, root, p, true, count, seed);
        }
        else if (table->programs[p].wanted)
        {
            const uint32_t slot = started % 4u;
            failures += modules_answered(children[slot], answers[slot]) ? 0u : 1u;
            answers[slot] = tmpfile();
            fflush(NULL);
            children[slot] = answers[slot] != NULL ? fork() : -1;
            if (children[slot] == 0)
            {
                dup2(fileno(answers[slot]), STDOUT_FILENO);
                const uint32_t wrong = modules_prove_program(table, root, p, false, count, seed);
                _exit(fflush(stdout) == 0 && wrong == 0u ? 0 : 1);
            }
            started += 1u;
        }
    }
    for (uint32_t i = 0u; i < 4u; i += 1u)
    {
        const uint32_t slot = (started + i) % 4u;
        failures += modules_answered(children[slot], answers[slot]) ? 0u : 1u;
    }
    for (uint32_t k = 0u; k < MODULES_KINDS; k += 1u)
    {
        const bool tried = renames ? modules_tried->renamed[k] != 0u : modules_tried->planted[0][k] != 0u && modules_tried->planted[1][k] != 0u;
        failures += tried ? 0u : 1u;
        if (!tried)
        {
            printf("nothing was %s for the kind %s, so this proves nothing about it\n", renames ? "renamed" : "planted both against the order and as allowed", modules_kinds[k]);
        }
    }
    if (!renames && modules_tried->swapped == 0u)
    {
        failures += 1u;
        printf("no use was swapped for another one\n");
    }
    munmap(modules_tried, sizeof(ModulesTried));
    modules_tried = &modules_tried_here;
    printf("modules: %u failures\n", failures);
    return failures;
}

// ---------------------------------------------------------------------------
// The self-test: a small program (src/tests/tools/ci/modules), changed in memory
// ---------------------------------------------------------------------------

typedef struct ModulesEdit ModulesEdit;
struct ModulesEdit
{
    const char* file;
    const char* from; // is there once
    const char* to;
};

typedef struct ModulesCase ModulesCase;
struct ModulesCase
{
    const char* what;
    ModulesEdit edits[3];
    uint32_t problems;
    const char* says; // a part of the judge's answer
};

#define BUSTER_MODULES_BASE_END "#define BASE_PLAIN _Pragma(\"clang loop unroll(disable)\")\n"
// A list in base.h whose rows are a macro of whoever expands it. The file itself expands it once, for an enumeration.
#define BUSTER_MODULES_BASE_LIST "#define BASE_LIST BASE_ROW(1) BASE_ROW(2)\n#define BASE_ROW(x) BASE_ROW_##x,\nenum { BASE_LIST };\n#undef BASE_ROW\n"
#define BUSTER_MODULES_FIRST(use) { "first.c", "    // here\n", "    result += " use ";\n" }
#define BUSTER_MODULES_THIRD(use) { "third.c", "    // here\n", "    result += " use ";\n" }
#define BUSTER_MODULES_PASTE(text) { "first.c", "// top\n", "#define FIRST_PASTE(x) " text "\n" }
// Lines of the fixture's table.
#define BUSTER_MODULES_ONE "program one main.c -std=c17\n"
#define BUSTER_MODULES_TWO "program two main.c -std=c17 -DEXTRA=1\n"
#define BUSTER_MODULES_CIRCLE "circle first second function second_function one two\n"
#define BUSTER_MODULES_HOOK "hook   hooks base   type     Base            one two\n"
#define BUSTER_MODULES_HOOKS "hooks part low\n"
#define BUSTER_MODULES_TEST { "modules.txt", BUSTER_MODULES_HOOK, BUSTER_MODULES_HOOK "test base base_test.c\n" }
// A line that no program sees, but the text has it.
#define BUSTER_MODULES_INCLUDE(what) { "second.c", "#include \"second.h\"\n", "#include \"second.h\"\n#if 0\n#include " what "\n#endif\n" }
// The module `hooks` inside of the area `low`, where its hook is a circle.
#define BUSTER_MODULES_INSIDE \
    { "modules.txt", "area part apart low\nmodule hooks  hooks.h\n", "area part apart low\n" }, { "modules.txt", "module base   base.h\n", "module hooks  hooks.h\nmodule base   base.h\n" }, \
        { "modules.txt", BUSTER_MODULES_HOOK, "circle hooks base   type     Base            one two\n" }
#define BUSTER_MODULES_WHY "because second begins what first ends\n"
#define BUSTER_MODULES_WHY_HOOK "because hooks takes a structure of the area that it is apart from\n"
// Another use of the module `hooks`, and a line for it.
#define BUSTER_MODULES_MORE { "hooks.h", "base != 0;", "base != 0 && base_function();" }
#define BUSTER_MODULES_MORE_HOOK "hook   hooks base   function base_function   one two\n"
// Only `base` reaches the system, in the area `low`. The other programs' file of the same area declares a function that does.
#define BUSTER_MODULES_WAY(more) { "modules.txt", BUSTER_MODULES_WHY, "way base low\ncalls getpid syscall\n" more BUSTER_MODULES_WHY }
#define BUSTER_MODULES_PAST(names) "because it has to\npast first.c " names "\n"
#define BUSTER_MODULES_DECLARES { "base.h", "#include <stddef.h>\n", "#include <stddef.h>\nint getpid(void);\n" }
#define BUSTER_MODULES_ASM(text) BUSTER_MODULES_FIRST("1; __asm__ volatile(\"" text "\")")

static const ModulesCase modules_cases[] = {
    { "the program as it is", { { 0 } }, 0u, ", 0 lines #include between them, 0 problems" },
    // Ways to the system.
    { "a call that only another module may make", { BUSTER_MODULES_WAY(""), BUSTER_MODULES_DECLARES, BUSTER_MODULES_FIRST("getpid()") }, 1u, "first.c:11: first of first reaches the system by getpid, which only base may, in one two\n" },
    { "one that it hands on", { BUSTER_MODULES_WAY(""), BUSTER_MODULES_DECLARES, BUSTER_MODULES_FIRST("(getpid != 0)") }, 1u, "first of first reaches the system by getpid, which only base may, in one two\n" },
    { "one that it declares itself", { BUSTER_MODULES_WAY(""), { "first.c", "// top\n", "int getpid(void);\n" }, BUSTER_MODULES_FIRST("getpid()") }, 1u, "first of first reaches the system by getpid, which only base may, in one two\n" },
    { "one in one program alone", { BUSTER_MODULES_WAY(""), BUSTER_MODULES_DECLARES, { "first.c", "    // extra\n", "    result += getpid();\n" } }, 1u, "first of first reaches the system by getpid, which only base may, in two\n" },
    { "one by the module that may", { BUSTER_MODULES_WAY(""), { "base.h", "    return base_table[0];\n", "    int getpid(void);\n    return base_table[0] + getpid();\n" } }, 0u, ", 0 problems" },
    { "one in another area", { BUSTER_MODULES_WAY(""), BUSTER_MODULES_DECLARES, BUSTER_MODULES_THIRD("getpid()") }, 0u, ", 0 problems" },
    { "a function of the program with such a name", { BUSTER_MODULES_WAY(""), { "base.h", "#include <stddef.h>\n", "#include <stddef.h>\nstatic int getpid(void)\n{\n    return 1;\n}\n" }, BUSTER_MODULES_FIRST("getpid()") }, 0u, ", 0 problems" },
    { "a function that may", { BUSTER_MODULES_WAY(BUSTER_MODULES_PAST("first")), BUSTER_MODULES_DECLARES, BUSTER_MODULES_FIRST("getpid()") }, 0u, ", 0 problems" },
    { "all of a file may", { BUSTER_MODULES_WAY(BUSTER_MODULES_PAST("*")), BUSTER_MODULES_DECLARES, BUSTER_MODULES_FIRST("getpid()") }, 0u, ", 0 problems" },
    { "another function of the file may", { BUSTER_MODULES_WAY(BUSTER_MODULES_PAST("other")), BUSTER_MODULES_DECLARES, BUSTER_MODULES_FIRST("getpid()") }, 2u, "nothing that other names reaches the system by itself\n" },
    { "a function that may, and doesn't", { BUSTER_MODULES_WAY(BUSTER_MODULES_PAST("first")) }, 1u, "nothing that first names reaches the system by itself\n" },
    { "the instruction itself", { BUSTER_MODULES_WAY(""), BUSTER_MODULES_ASM("syscall") }, 1u, "first of first reaches the system by the-instruction-syscall, which only base may, in one two\n" },
    { "the instruction among others", { BUSTER_MODULES_WAY(""), BUSTER_MODULES_ASM("nop; syscall; nop") }, 1u, "by the-instruction-syscall, which only base may, in one two\n" },
    { "another instruction", { BUSTER_MODULES_WAY(""), BUSTER_MODULES_ASM("nop") }, 0u, ", 0 problems" },
    // The #include lines count where an area has tests.
    { "a header of a later module", { BUSTER_MODULES_TEST }, 1u, "first.c:3: first includes second.h, whose module comes later or stands apart\n" },
    { "a header of its own, by a longer way", { BUSTER_MODULES_TEST, BUSTER_MODULES_INCLUDE("\"none/../second.h\"") }, 1u, ", 6 lines #include between them, 1 problems" },
    { "another module's code", { BUSTER_MODULES_TEST, BUSTER_MODULES_INCLUDE("\"first.c\"") }, 2u, "second.c:4: second includes first.c, another module's code\n" },
    { "what another module keeps for itself", { BUSTER_MODULES_TEST, BUSTER_MODULES_INCLUDE("\"first_internal.h\"") }, 2u, "second.c:4: second includes first_internal.h, which another module keeps for itself\n" },
    { "a header that the rules leave out", { BUSTER_MODULES_TEST, BUSTER_MODULES_INCLUDE("\"stand_in.h\"") }, 2u, "second.c:4: second includes stand_in.h, which is no module's\n" },
    { "a header by its place below src", { BUSTER_MODULES_TEST, BUSTER_MODULES_INCLUDE("<buster/none.h>") }, 2u, "second.c:4: second includes src/buster/none.h, which is no module's\n" },
    // A program's one file.
    { "a header in front of the attribute", { { "whole.c", "#include \"second.h\"\n", "#include \"second.h\"\n#include \"first_internal.h\"\n" } }, 1u, "whole.c:4: first_internal.h stands outside of the attribute, so that others could see its names\n" },
    { "<assert.h> inside of the attribute", { { "state.h", "typedef struct State State;\n", "typedef struct State State;\n# include\t<assert.h>\n" } }, 1u, "whole.c:5: state.h includes <assert.h>, which stands in front of the attribute alone\n" },
    { "a header among the code", { { "whole.c", "#include \"first.c\"\n", "#include \"first_internal.h\"\n#include \"first.c\"\n" } }, 1u, "whole.c:10: first_internal.h is a header, and stands inside of the attribute for code\n" },
    { "code among the headers", { { "whole.c", "#include \"first.c\"\n", "" }, { "whole.c", "#include \"hooks.h\"\n", "#include \"hooks.h\"\n#include \"first.c\"\n" } }, 1u, "whole.c:7: first.c is code, and stands inside of the attribute for headers\n" },
    { "code outside of the attribute", { { "whole.c", "#include \"first.c\"\n", "" }, { "whole.c", "#include \"second.c\"\n", "#include \"second.c\"\n#include \"first.c\"\n" } }, 1u, "whole.c:9: first.c stands outside of the attribute" },
    { "a header that belongs in front, inside", { { "whole.c", "#include \"second.h\"\n", "" }, { "whole.c", "#include \"hooks.h\"\n", "#include \"hooks.h\"\n#include \"second.h\"\n" } }, 1u, "whole.c:6: second.h stands inside of the attribute, and belongs outside\n" },
    { "its code inside", { { "whole.c", "#include \"second.c\"\n", "" }, { "whole.c", "#include \"first.c\"\n", "#include \"first.c\"\n#include \"second.c\"\n" } }, 1u, "whole.c:10: second.c stands inside of the attribute, and belongs outside\n" },
    { "an attribute for functions alone around the headers", { { "whole.c", "any(function, variable(is_global))", "any(function)" } }, 2u, "whole.c:5: state.h stands behind an attribute that isn't one of the two\n" },
    { "a module's code without its second file", { { "modules.txt", "module first  first.c", "module first  first_more.c first.c" } }, 2u, "whole.c: first_more.c isn't there, but others of first are\n" },
    { "code that is there twice", { { "whole.c", "#include \"first.c\"\n", "#include \"first.c\"\n#include \"first.c\"\n" } }, 1u, "whole.c:11: first.c is there twice\n" },
    { "the code of a header in front that is missing", { { "whole.c", "#include \"second.c\"\n", "" } }, 0u, NULL },
    { "the same in a program that ships", { { "whole.c", "#include \"second.c\"\n", "" }, { "modules.txt", BUSTER_MODULES_TWO, BUSTER_MODULES_TWO "program ships whole.c -std=c17\n" }, { "second.h", "static int second_other(void);\n", "static int second_other(void);\nstatic int second(State* state);\n" } }, 3u, "whole.c: second.c isn't there, but others of second are\n" },
    { "something behind the entry", { { "whole.c", "#include \"third.c\"\n", "#include \"third.c\"\n#include \"state.h\"\n" } }, 2u, "whole.c: third.c isn't the last file that it includes\n" },
    { "the entry inside of the attribute", { { "whole.c", "#pragma clang attribute pop\n#include \"third.c\"\n", "#include \"third.c\"\n#pragma clang attribute pop\n" } }, 1u, "whole.c:11: third.c is the entry, and stands inside of the attribute\n" },
    { "no entry", { { "whole.c", "#include \"third.c\"\n", "" } }, 1u, "whole.c: third.c isn't the last file that it includes\n" },
    { "a header in front that is no longer there", { { "whole.c", "#include \"base.h\"\n", "" } }, 1u, "modules.txt:32: whole.c doesn't include base.h\n" },
    { "a header of the system", { BUSTER_MODULES_TEST, BUSTER_MODULES_INCLUDE("<none.h>") }, 1u, ", 5 lines #include between them, 1 problems" },
    // Names of each kind through a header that the file includes anyway: `first` may use those of `base`, not of `second`.
    { "a type, allowed", { BUSTER_MODULES_FIRST("(int)sizeof(Base*)") }, 0u, NULL },
    { "a type", { BUSTER_MODULES_FIRST("(int)sizeof(Second*)") }, 1u, "first uses the type Second of second" },
    { "a type whose name stands before it, in an allowed module", { { "state.h", "typedef struct State State;\n", "typedef struct State State;\ntypedef struct Second Second;\n" }, { "second.h", "typedef struct Second Second;\n", "" }, BUSTER_MODULES_FIRST("(int)sizeof(Second*)") }, 1u, "first uses the type Second of second" },
    { "a type by its tag", { BUSTER_MODULES_FIRST("(int)sizeof(struct Second)") }, 1u, "first uses the type Second of second" },
    { "an enumerator, allowed", { BUSTER_MODULES_FIRST("BASE_TWO") }, 0u, NULL },
    { "an enumerator", { BUSTER_MODULES_FIRST("SECOND_ONE") }, 1u, "first uses the enumerator SECOND_ONE of second" },
    { "a macro, allowed", { BUSTER_MODULES_FIRST("BASE_OTHER_MACRO") }, 0u, NULL },
    { "a macro", { BUSTER_MODULES_FIRST("SECOND_VALUE") }, 1u, "first uses the macro SECOND_VALUE of second" },
    { "a macro whose name ## makes in one that is undefined later", { BUSTER_MODULES_PASTE("SECOND_M##x\n#undef FIRST_PASTE") }, 1u, "first uses the macro SECOND_MACRO of second" },
    { "a macro in brackets, in one without parameters", { { "first.c", "// top\n", "#define FIRST_BRACKETS (SECOND_MACRO)\n" } }, 1u, "first uses the macro SECOND_MACRO of second" },
    { "a macro in a condition", { { "first.c", "// top\n", "#ifdef SECOND_VALUE\n#endif\n" } }, 1u, "first uses the macro SECOND_VALUE of second" },
    { "an inline function, allowed", { BUSTER_MODULES_FIRST("base_inline(&state->base)") }, 0u, NULL },
    { "an inline function", { BUSTER_MODULES_FIRST("second_inline()") }, 1u, "first uses the inline second_inline of second" },
    { "a function, allowed", { BUSTER_MODULES_FIRST("base_function()") }, 0u, NULL },
    { "a function", { BUSTER_MODULES_FIRST("second_other()") }, 1u, "first uses the function second_other of second" },
    { "a function's address", { BUSTER_MODULES_FIRST("(second_other != 0)") }, 1u, "first uses the function second_other of second" },
    { "a table, allowed", { BUSTER_MODULES_FIRST("base_table[1]") }, 0u, NULL },
    { "a table", { BUSTER_MODULES_FIRST("second_table[1]") }, 1u, "first uses the table second_table of second" },
    { "a field, allowed", { BUSTER_MODULES_FIRST("state->base.other") }, 0u, NULL },
    { "a field of a shared structure, which an owner line gives to another module", { BUSTER_MODULES_FIRST("state->late") }, 1u, "first uses the field State.late of second" },
    { "a field behind a cast", { BUSTER_MODULES_FIRST("((Second*)state)->count") }, 1u, "first uses the field Second.count of second" },
    // A name with several definitions: which one a text means, and for whom it counts.
    { "a macro that its user defines too, but later", { { "first.c", "// top\n", "#define FIRST_ALIAS SECOND_VALUE\n" }, BUSTER_MODULES_FIRST("FIRST_ALIAS"), { "first.c", "base_inline(&state->base);\n}\n", "base_inline(&state->base);\n}\n#undef SECOND_VALUE\n#define SECOND_VALUE 99\n" } }, 1u, "first.c:6: first uses the macro SECOND_VALUE of second" },
    { "a macro of the same file and another module that comes later", { { "modules.txt", "second.c moved_*", "second.c moved_* MOVED_*" }, { "second.c", "static int moved_function(int value)\n", "#define MOVED_ALIAS SECOND_LATE\n#define SECOND_LATE 1\nstatic int moved_function(int value)\n" } }, 1u, "base uses the macro SECOND_LATE of second" },
    { "the same in a function that moves", { { "second.c", "    // moved\n", "#define MOVED_ALIAS SECOND_LATE\n#undef MOVED_ALIAS\n" }, { "second.c", "static int second_function(void)\n", "#define SECOND_LATE 1\nstatic int second_function(void)\n" } }, 1u, "base uses the macro SECOND_LATE of second" },
    { "a macro that its user defines before", { { "first.c", "// top\n", "#undef SECOND_VALUE\n#define SECOND_VALUE 99\n#define FIRST_ALIAS SECOND_VALUE\n" }, BUSTER_MODULES_FIRST("FIRST_ALIAS") }, 0u, NULL },
    { "a list whose rows the expanding file defines", { { "base.h", BUSTER_MODULES_BASE_END, BUSTER_MODULES_BASE_LIST BUSTER_MODULES_BASE_END }, { "first.c", "// top\n", "#define BASE_ROW(x) +(x)\n" }, BUSTER_MODULES_FIRST("BASE_LIST") }, 0u, NULL },
    { "a list whose rows another module defines", { { "base.h", BUSTER_MODULES_BASE_END, BUSTER_MODULES_BASE_LIST BUSTER_MODULES_BASE_END }, { "second.h", "#define SECOND_MACRO 3\n", "#define SECOND_MACRO 3\n#define BASE_ROW(x) +(x)\n" }, BUSTER_MODULES_FIRST("BASE_LIST") }, 1u, "first uses the macro BASE_ROW of second" },
    { "the same by another macro's text", { { "base.h", BUSTER_MODULES_BASE_END, BUSTER_MODULES_BASE_LIST "#define BASE_MORE 1 BASE_LIST\n" BUSTER_MODULES_BASE_END }, { "second.h", "#define SECOND_MACRO 3\n", "#define SECOND_MACRO 3\n#define BASE_ROW(x) +(x)\n" }, BUSTER_MODULES_FIRST("BASE_MORE") }, 1u, "first uses the macro BASE_ROW of second" },
    { "the same, but the expanding file has its own again", { { "base.h", BUSTER_MODULES_BASE_END, BUSTER_MODULES_BASE_LIST BUSTER_MODULES_BASE_END }, { "second.h", "#define SECOND_MACRO 3\n", "#define SECOND_MACRO 3\n#define BASE_ROW(x) +(x)\n" }, { "first.c", "    // here\n", "#undef BASE_ROW\n#define BASE_ROW(x) -(x)\n    result += BASE_LIST;\n" } }, 0u, NULL },
    { "a word handed over before it is a macro", { { "base.h", BUSTER_MODULES_BASE_END, "#define BASE_LEFT(x, y) x\nenum { BASE_TAKEN = BASE_LEFT(1, SECOND_VALUE) };\n" BUSTER_MODULES_BASE_END } }, 0u, NULL },
    { "the same, but nobody expands it there", { { "base.h", BUSTER_MODULES_BASE_END, BUSTER_MODULES_BASE_LIST BUSTER_MODULES_BASE_END }, { "second.h", "#define SECOND_MACRO 3\n", "#define SECOND_MACRO 3\n#define BASE_ROW(x) +(x)\n" } }, 0u, NULL },
    // A structure behind a pointer, whose name any file can declare for itself.
    { "a pointer to a structure", { { "first.c", "// top\n", "static Second* first_keeps;\n" } }, 0u, NULL },
    { "such a name, declared", { { "first.c", "// top\n", "typedef struct Second Second;\n" } }, 0u, NULL },
    { "another name for the structure", { { "first.c", "// top\n", "typedef struct Second FirstSecond;\n" } }, 1u, "first uses the type Second of second" },
    { "an array of such pointers", { { "first.c", "// top\n", "static const Second* const* first_keeps[2];\n" } }, 0u, NULL },
    { "a pointer to an array of it", { { "first.c", "// top\n", "static Second (*first_rows)[2];\n" } }, 1u, "first uses the type Second of second" },
    { "a function's result that leads to such an array", { { "first.c", "// top\n", "static const Second (*(*first_rows)(void))[2][3];\n" } }, 1u, "first uses the type Second of second" },
    { "a parameter that is one", { { "first.c", "// top\n", "static void (*first_takes)(int, Second (*)[2]);\n" } }, 1u, "first uses the type Second of second" },
    { "a pointer to it as an atomic value", { { "first.c", "// top\n", "static _Atomic(Second)* first_value;\n" } }, 1u, "first uses the type Second of second" },
    { "a pointer to an array of pointers", { { "first.c", "// top\n", "static Second* (*first_rows)[2];\n" } }, 0u, NULL },
    { "a pointer to a function that returns it", { { "first.c", "// top\n", "static Second (*first_calls)(void);\n" } }, 0u, NULL },
    { "functions that take and return them", { { "first.c", "// top\n", "static Second* first_passes(struct Second* a, int (*b)(Second*));\n" } }, 0u, NULL },
    { "the structure itself", { { "first.c", "// top\n", "static Second first_keeps;\n" } }, 1u, "first uses the type Second of second" },
    { "an array of the structure", { { "first.c", "// top\n", "static Second first_keeps[2];\n" } }, 1u, "first uses the type Second of second" },
    { "a function that takes the structure", { { "first.c", "// top\n", "static int first_takes(Second a);\n" } }, 1u, "first uses the type Second of second" },
    { "a pointer to an enumeration, which can't be declared alone", { { "first.c", "// top\n", "static SecondKind* first_keeps;\n" } }, 1u, "first uses the type SecondKind of second" },
    { "a pointer to a structure of another area", { { "modules.txt", BUSTER_MODULES_WHY_HOOK BUSTER_MODULES_HOOK, "" } }, 1u, "hooks uses the type Base of base" },
    // The list.
    { "one name for another, so that their number stays", { { "first.c", "second_function()", "second_other()" } }, 2u, "first uses the function second_other of second" },
    { "a line that nothing needs any more", { { "first.c", "second_function() + ", "" } }, 1u, "first no longer uses the function second_function of second in one two" },
    { "a use in one program alone, behind its switch", { { "first.c", "    // extra\n", "    result += second_inline();\n" } }, 1u, "stands apart, in two\n" },
    { "a line for one of the two programs", { { "modules.txt", "second_function one two", "second_function one" } }, 1u, "stands apart, in two\n" },
    { "a line of another kind", { { "modules.txt", "second function second_function", "second inline second_function" } }, 2u, "first uses the function second_function of second" },
    { "a hook without a line", { BUSTER_MODULES_MORE }, 1u, "hooks uses the function base_function of base, which comes later or stands apart, in one two" },
    { "a hook with a line", { BUSTER_MODULES_MORE, { "modules.txt", BUSTER_MODULES_HOOK, BUSTER_MODULES_HOOK BUSTER_MODULES_MORE_HOOK } }, 0u, NULL },
    { "a hook with a line and a reason of its own", { BUSTER_MODULES_MORE, { "modules.txt", BUSTER_MODULES_HOOK, BUSTER_MODULES_HOOK "because it is new\n" BUSTER_MODULES_MORE_HOOK } }, 0u, NULL },
    { "an earlier area that is kept apart", { BUSTER_MODULES_THIRD("hooks_value(&state->base)") }, 1u, "third uses the inline hooks_value of hooks, which comes later or stands apart, and no hook may lead there, in one two" },
    { "the first area uses a later one", { { "second.c", "static int second_other(void)\n{\n    return second_inline()", "static int third(State* state);\nstatic int second_other(void)\n{\n    return second_inline() + third(0)" } }, 1u, "second uses the function third of third, which comes later or stands apart, and no hook may lead there, in one two" },
    // Who writes a name uses it.
    { "a macro that nobody expands", { { "first.c", "// top\n", "#define FIRST_CHAIN FIRST_LINK\n#define FIRST_LINK SECOND_MACRO\n" } }, 1u, "first uses the macro SECOND_MACRO of second" },
    { "an allowed macro that leads to another one through a third", { { "base.h", "#define BASE_OUTER BASE_MACRO", "#define BASE_LINK SECOND_MACRO\n#define BASE_OUTER BASE_LINK" }, BUSTER_MODULES_FIRST("BASE_OUTER") }, 1u, "base uses the macro SECOND_MACRO of second" },
    { "such a chain in a module that may use it all", { BUSTER_MODULES_THIRD("SECOND_OUTER + BASE_OUTER") }, 0u, NULL },
    { "a macro handed to another one by its name, allowed", { BUSTER_MODULES_FIRST("BASE_LIST(BASE_ROW)") }, 0u, NULL },
    { "a macro handed to another one by its name", { BUSTER_MODULES_FIRST("BASE_LIST(SECOND_ROW)") }, 1u, "first uses the macro SECOND_ROW of second" },
    { "a function in a macro's text", { { "first.c", "#define FIRST_MACRO 5", "#define FIRST_MACRO second_other()" } }, 1u, "first uses the function second_other of second" },
    { "a function in the text of an allowed module's macro", { { "base.h", "#define BASE_OUTER BASE_MACRO", "#define BASE_OUTER second_other()" }, BUSTER_MODULES_FIRST("BASE_OUTER") }, 1u, "base uses the function second_other of second" },
    { "a macro that the file defines for itself, too", { { "first.c", "// top\n", "#undef SECOND_VALUE\n#define SECOND_VALUE 9\n#define FIRST_OWN SECOND_VALUE\n" } }, 0u, NULL },
    { "an inline function of an allowed module that uses others", { BUSTER_MODULES_THIRD("second_inline()") }, 0u, NULL },
    // Names made with ##.
    { "a macro made with ##, allowed", { BUSTER_MODULES_PASTE("x##_OTHER_MACRO"), BUSTER_MODULES_FIRST("FIRST_PASTE(BASE)") }, 0u, NULL },
    { "a macro made with ##", { BUSTER_MODULES_PASTE("x##_VALUE"), BUSTER_MODULES_FIRST("FIRST_PASTE(SECOND)") }, 1u, "first uses the macro SECOND_VALUE of second" },
    { "a macro that ## could make", { BUSTER_MODULES_PASTE("SECOND_##x") }, 8u, "first uses the macro SECOND_INNER of second" },
    { "an enumerator made with ##, allowed", { BUSTER_MODULES_PASTE("x##_TWO"), BUSTER_MODULES_FIRST("FIRST_PASTE(BASE)") }, 0u, NULL },
    { "an enumerator made with ##", { BUSTER_MODULES_PASTE("x##_TWO"), BUSTER_MODULES_FIRST("FIRST_PASTE(SECOND)") }, 1u, "first uses the enumerator SECOND_TWO of second" },
    { "a function made with ##, allowed", { BUSTER_MODULES_PASTE("x##_function"), BUSTER_MODULES_FIRST("FIRST_PASTE(base)()") }, 0u, NULL },
    { "a function made with ##", { BUSTER_MODULES_PASTE("x##_other"), BUSTER_MODULES_FIRST("FIRST_PASTE(second)()") }, 1u, "first uses the function second_other of second" },
    { "a field made with ##, allowed", { BUSTER_MODULES_PASTE("x##ly"), BUSTER_MODULES_FIRST("state->FIRST_PASTE(ear)") }, 0u, NULL },
    { "a field in a structure in a union, neither with a name", { { "state.h", "    int late;\n", "    union { struct { int late; int later; }; long both; };\n" }, BUSTER_MODULES_FIRST("state->late") }, 1u, "first uses the field State.late of second" },
    { "a field made with ##", { BUSTER_MODULES_PASTE("x##te"), BUSTER_MODULES_FIRST("state->FIRST_PASTE(la)") }, 1u, "first uses the field State.late of second" },
    { "## between two parameters", { { "first.c", "// top\n", "#define FIRST_PASTE(x, y) x##y\n" } }, 1u, "first.c:6: ## joins nothing but parameters" },
    // offsetof.
    { "offsetof, allowed", { BUSTER_MODULES_FIRST("(int)offsetof(State, early)") }, 0u, NULL },
    { "offsetof", { BUSTER_MODULES_FIRST("(int)offsetof(State, late)") }, 1u, "first uses the field State.late of second" },
    { "offsetof in an assertion", { { "first.c", "// top\n", "_Static_assert(offsetof(State, late) != 0, \"\");\n" } }, 1u, "first uses the field State.late of second" },
    { "offsetof in a macro", { { "first.c", "// top\n", "#define FIRST_LATE offsetof(State, late)\n" }, BUSTER_MODULES_FIRST("(int)FIRST_LATE") }, 1u, "first uses the field State.late of second" },
    { "offsetof in a macro that is given the field", { { "first.c", "// top\n", "#define FIRST_PLACE(field) offsetof(State, field)\n" }, BUSTER_MODULES_FIRST("(int)FIRST_PLACE(late)") }, 1u, "first uses the field State.late of second" },
    // Definitions that shall move: they belong to their new module already.
    { "a definition that moves", { { "second.c", "    // moved\n", "    value += SECOND_VALUE;\n" } }, 1u, "base uses the macro SECOND_VALUE of second" },
    { "the same if it stays", { { "second.c", "    // moved\n", "    value += SECOND_VALUE;\n" }, { "modules.txt", "moves base    second.c moved_*\n", "" } }, 0u, NULL },
    { "an assertion behind it", { { "second.c", "    return value + BASE_MACRO;\n}\n", "    return value + BASE_MACRO;\n}\n_Static_assert(SECOND_VALUE == 4, \"\");\n" } }, 1u, "base uses the macro SECOND_VALUE of second" },
    { "an assertion about a macro between them", { { "second.c", "    return value + BASE_MACRO;\n}\n", "    return value + BASE_MACRO;\n}\n#define SECOND_LATER SECOND_VALUE\n#define SECOND_LAST 1\n_Static_assert(SECOND_LATER == 4, \"\");\n" } }, 0u, NULL },
    { "an assertion about two of them, which goes with the nearer one", { { "second.c", "    return value + BASE_MACRO;\n}\n", "    return value + BASE_MACRO;\n}\n#define SECOND_LATER 4\n#define moved_limit 5\n_Static_assert(SECOND_LATER < moved_limit, \"\");\n" } }, 1u, "base uses the macro SECOND_LATER of second" },
    { "a macro between them that it doesn't name", { { "second.c", "    return value + BASE_MACRO;\n}\n", "    return value + BASE_MACRO;\n}\n#define SECOND_LATER 4\n_Static_assert(SECOND_VALUE == 4, \"\");\n#ifdef SECOND_LATER\n#endif\n" } }, 1u, "base uses the macro SECOND_VALUE of second" },
    { "a macro of another file in the same line, 9, as the one between them", { { "second.c", "    return value + BASE_MACRO;\n}\n", "    return value + BASE_MACRO;\n}\n#define moved_limit 5\n_Static_assert(SECOND_VALUE < moved_limit, \"\");\n" }, { "first.c", "// top\n", "\n\n\n#define FIRST_LINE 9\n" } }, 1u, "base uses the macro SECOND_VALUE of second" },
    { "an assertion about a macro before the definition", { { "second.c", "static int moved_function(int value)\n", "#define SECOND_EARLY 1\nstatic int moved_function(int value)\n" }, { "second.c", "    return value + BASE_MACRO;\n}\n", "    return value + BASE_MACRO;\n}\n_Static_assert(SECOND_EARLY != 0, \"\");\n" } }, 1u, "base uses the macro SECOND_EARLY of second" },
    { "a macro between it and its assertion", { { "second.c", "    return value + BASE_MACRO;\n}\n", "    return value + BASE_MACRO;\n}\n#define SECOND_LATER SECOND_VALUE\n_Static_assert(BASE_MACRO == 1, \"\");\n" } }, 0u, NULL },
    { "a macro in its middle", { { "second.c", "    // moved\n", "#define MOVED_VALUE SECOND_VALUE\n#undef MOVED_VALUE\n" } }, 1u, "base uses the macro SECOND_VALUE of second" },
    { "a line for a definition that isn't there", { { "modules.txt", "second.c moved_*", "second.c moved_* gone" } }, 1u, "the file has no gone" },
    { "a line for a macro in another definition's middle", { { "modules.txt", "second.c moved_*", "second.c moved_* MOVED_*" }, { "second.c", "    // moved\n", "#define MOVED_VALUE 1\n#undef MOVED_VALUE\n" } }, 1u, "the file has no MOVED_*" },
    { "a line whose definitions a later line takes", { { "modules.txt", "moves base    second.c moved_*\n", "moves second  second.c moved_function\nmoves base    second.c moved_*\n" } }, 1u, "the file has no moved_function, or a later line takes it" },
    { "a line for a field that nobody uses", { { "modules.txt", "State.late", "State.late State.gone" } }, 1u, "nobody uses a field State.gone" },
    { "a file without a line", { { "modules.txt", "outside stand_in.h\n", "" } }, 1u, "stand_in.h: no line of modules.txt has this file" },
    { "a file of conditions alone without a line", { { "modules.txt", "state.h conditions.h", "state.h" } }, 1u, "conditions.h: no line of modules.txt has this file" },
    { "a file that no program has", { { "modules.txt", "state.h conditions.h", "state.h conditions.h expected.txt" } }, 1u, "expected.txt: modules.txt names this file, but no program there has it" },
    { "such a file outside the rules", { { "modules.txt", "outside stand_in.h\n", "outside stand_in.h expected.txt\n" } }, 1u, "expected.txt: modules.txt names this file, but no program there has it" },
    { "a function that stands outside the rules", { BUSTER_MODULES_FIRST("stand_in(1)") }, 0u, NULL },
    { "a switch, which the build gives", { BUSTER_MODULES_FIRST("MAIN_SWITCH") }, 0u, NULL },
    { "another macro of the entry file", { BUSTER_MODULES_FIRST("MAIN_OTHER") }, 1u, "first uses the macro MAIN_OTHER of entry" },
};

// Which statements write a field, or hand it to something that can: `first` has each one alone.
typedef struct ModulesWriting ModulesWriting;
struct ModulesWriting
{
    const char* what;
    const char* text;
    const char* field;
    bool writes;
    bool top; // a definition of its own
};

static const ModulesWriting modules_writings[] = {
    { "a read", "result += state->early;", "State.early", false, false },
    { "an assignment", "state->early = 1;", "State.early", true, false },
    { "an assignment with an operation", "state->early += 1;", "State.early", true, false },
    { "a step", "state->early++;", "State.early", true, false },
    { "a step before", "--state->early;", "State.early", true, false },
    { "a part", "state->base.value = 1;", "Base.value", true, false },
    { "what has the part", "state->base.value = 1;", "State.base", true, false },
    { "an element", "state->list[1] = 1;", "State.list", true, false },
    { "an index", "state->list[state->early] = 1;", "State.early", false, false },
    { "what a field points to", "state->behind[1] = 1;", "State.behind", true, false },
    { "the same with *", "*state->behind = 1;", "State.behind", true, false },
    { "the same with a sum", "*(1 + state->behind) = 1;", "State.behind", true, false },
    { "another structure behind a pointer", "state->next->early = 1;", "State.next", false, false },
    { "the same one behind an address", "(&state->base)->value = 1;", "State.base", true, false },
    { "the same one behind an array", "state->many->value = 1;", "State.many", true, false },
    { "an address for a function", "base_set(&state->early);", "State.early", true, false },
    { "an address for one that only reads", "base_look(&state->early);", "State.early", false, false },
    { "an array for a function", "base_set(state->list);", "State.list", true, false },
    { "an address behind a cast", "base_set((int*)(Base*)&state->early);", "State.early", true, false },
    { "the first of two", "base_set(result != 0 ? &state->early : state->list);", "State.early", true, false },
    { "the second of two", "base_set(result != 0 ? &state->early : state->list);", "State.list", true, false },
    { "the last of a row", "base_set((state->behind, &state->early));", "State.early", true, false },
    { "the first of a row", "base_set((state->behind, &state->early));", "State.behind", false, false },
    { "an address that is kept", "int* const kept = &state->early;", "State.early", true, false },
    { "an address that is kept later", "int* kept; kept = &state->early;", "State.early", true, false },
    { "an address that is kept as another type", "void* const kept = &state->early;", "State.early", true, false },
    { "an address that is kept to read", "const int* const kept = &state->early;", "State.early", false, false },
    { "a pointer that is copied", "int* const kept = state->behind;", "State.behind", true, false },
    { "a pointer in an initializer", "const BaseKept kept = { state->behind };", "State.behind", true, false },
    { "a pointer in an initializer with names", "const BaseKept kept = { .place = state->behind };", "State.behind", true, false },
    { "a field with a name in an initializer", "const State other = { .early = 1 };", "State.early", true, false },
    { "a value in an initializer", "const int other[1] = { state->early };", "State.early", false, false },
    { "offsetof", "result += (int)offsetof(State, early);", "State.early", false, false },
    { "an atomic store", "__atomic_store_n(&state->early, 1, __ATOMIC_RELAXED);", "State.early", true, false },
    { "an atomic addition", "result += __atomic_fetch_add(&state->early, 1, __ATOMIC_RELAXED);", "State.early", true, false },
    { "an atomic load", "result += __atomic_load_n(&state->early, __ATOMIC_RELAXED);", "State.early", false, false },
    { "an address that is returned", "static int* first_place(State* state) { return &state->early; }", "State.early", true, true },
    { "an address that is returned to read", "static const int* first_place(State* state) { return &state->early; }", "State.early", false, true },
};

// Tables that can't be read, each with one wrong line.
static const ModulesCase modules_tables[] = {
    { "a module that isn't there", { { "modules.txt", "owner second ", "owner secnd " } }, 0u, "there is no module secnd" },
    { "a file that no module has", { { "modules.txt", "moves base    second.c", "moves base    sec.c" } }, 0u, "no module has the file sec.c" },
    { "a module twice", { { "modules.txt", "module first  first.c", "module base   first.c" } }, 0u, "the module base is there twice" },
    { "a file twice", { { "modules.txt", "module first  first.c", "module first  first.c base.h" } }, 0u, "base.h is there twice" },
    { "a hook inside an area", { { "modules.txt", "circle first second", "hook   first second" } }, 0u, "first and second stand in one area, so this is a circle" },
    { "a circle between two areas", { { "modules.txt", "hook   hooks base ", "circle hooks base " } }, 0u, "hooks and base stand in two areas, so this is a hook" },
    { "a hook out of the first area", { { "modules.txt", BUSTER_MODULES_HOOK, BUSTER_MODULES_HOOK "hook base hooks inline hooks_value one\n" } }, 0u, "no hook may lead from low to part" },
    { "a hook out of the first area into the last one", { { "modules.txt", BUSTER_MODULES_HOOK, BUSTER_MODULES_HOOK "hook second third function third one\n" } }, 0u, "no hook may lead from low to high" },
    { "a hook into a later area without that direction", { { "modules.txt", BUSTER_MODULES_HOOK, BUSTER_MODULES_HOOK "hook hooks third function third one\n" } }, 0u, "no hook may lead from part to high" },
    { "a hook into an area apart without that direction", { { "modules.txt", BUSTER_MODULES_HOOK, BUSTER_MODULES_HOOK "hook third hooks inline hooks_value one\n" } }, 0u, "no hook may lead from high to part" },
    { "a hook in front of its direction", { { "modules.txt", BUSTER_MODULES_HOOKS, "" }, { "modules.txt", BUSTER_MODULES_HOOK, BUSTER_MODULES_HOOK BUSTER_MODULES_HOOKS } }, 0u, "no hook may lead from part to low" },
    { "a direction out of the first area", { { "modules.txt", BUSTER_MODULES_HOOKS, "hooks low high\n" } }, 0u, "nothing may lead out of the first area, low" },
    { "a direction from nowhere", { { "modules.txt", BUSTER_MODULES_HOOKS, "hooks parts low\n" } }, 0u, "there is no area parts" },
    { "a direction to nowhere", { { "modules.txt", BUSTER_MODULES_HOOKS, "hooks part lower\n" } }, 0u, "there is no area lower" },
    { "a direction that needs no hook", { { "modules.txt", BUSTER_MODULES_HOOKS, "hooks high low\n" } }, 0u, "this area needs no hook to use low" },
    { "a direction into the area itself", { { "modules.txt", BUSTER_MODULES_HOOKS, "hooks part low part\n" } }, 0u, "this area needs no hook to use part" },
    { "two lines of directions for one area", { { "modules.txt", BUSTER_MODULES_HOOKS, BUSTER_MODULES_HOOKS "hooks part high\n" } }, 0u, "there is such a line already for part" },
    { "an area twice", { { "modules.txt", "area high apart part", "area part" } }, 0u, "the area part is there twice" },
    { "a second way", { BUSTER_MODULES_WAY("way first low\n") }, 0u, "can't read this line" },
    { "a way by a module that isn't there", { { "modules.txt", BUSTER_MODULES_WHY, "way basis low\ncalls getpid\n" BUSTER_MODULES_WHY } }, 0u, "there is no module basis" },
    { "a way in an area that isn't there", { { "modules.txt", BUSTER_MODULES_WHY, "way base lower\ncalls getpid\n" BUSTER_MODULES_WHY } }, 0u, "there is no area lower" },
    { "a way without calls", { { "modules.txt", BUSTER_MODULES_WHY, "way base low\n" BUSTER_MODULES_WHY } }, 0u, "`way`, `calls` and `past` belong together, and one of them is missing" },
    { "calls without a way", { { "modules.txt", BUSTER_MODULES_WHY, "calls getpid\n" BUSTER_MODULES_WHY } }, 0u, "`way`, `calls` and `past` belong together, and one of them is missing" },
    { "an exception without a reason", { BUSTER_MODULES_WAY("past first.c first\n") }, 0u, "no line `because` in front of this one says why first.c may do that" },
    { "an exception in a file that isn't there", { BUSTER_MODULES_WAY("because it has to\npast fourth.c first\n") }, 0u, "no module has the file fourth.c" },
    { "a circle without a reason", { { "modules.txt", BUSTER_MODULES_WHY, "" } }, 0u, "no line `because` in front of this one says why it is there" },
    { "a hook without a reason", { { "modules.txt", BUSTER_MODULES_WHY_HOOK, "hooks high part\n" } }, 0u, "no line `because` in front of this one says why it is there" },
    { "a reason twice", { { "modules.txt", BUSTER_MODULES_WHY_HOOK, BUSTER_MODULES_WHY } }, 0u, "this reason is there already, in line 27" },
    { "a reason for nothing", { { "modules.txt", BUSTER_MODULES_WHY, "because nobody uses it\n" BUSTER_MODULES_WHY } }, 0u, "modules.txt:27: this reason stands in front of no circle, no hook and no line `past`" },
    { "a reason at the end", { { "modules.txt", BUSTER_MODULES_HOOK, BUSTER_MODULES_HOOK "because it is the last line\n" } }, 0u, "modules.txt:31: this reason stands in front of no circle, no hook and no line `past`" },
    { "a reason without words", { { "modules.txt", BUSTER_MODULES_WHY, "because\n" } }, 0u, "can't read this line" },
    { "a test of a module that isn't there", { { "modules.txt", BUSTER_MODULES_HOOK, BUSTER_MODULES_HOOK "test basis base_test.c\n" } }, 0u, "modules.txt:31: there is no module basis" },
    { "a test without a file", { { "modules.txt", BUSTER_MODULES_HOOK, BUSTER_MODULES_HOOK "test base\n" } }, 0u, "modules.txt:31: can't read this line" },
    { "one file twice", { { "modules.txt", "whole whole.c third.c", "whole main.c third.c" } }, 0u, "modules.txt:32: main.c is there already" },
    { "one file with an entry that nobody has", { { "modules.txt", "whole whole.c third.c", "whole whole.c fourth.c" } }, 0u, "modules.txt:32: fourth.c is no file of this table yet" },
    { "a kind that isn't there", { { "modules.txt", "second function second_function", "second functions second_function" } }, 0u, "there is no kind functions" },
    { "a program that isn't there", { { "modules.txt", "second_function one two", "second_function one three" } }, 0u, "there is no program three" },
    { "an area that isn't there", { { "modules.txt", "area high apart part", "area high apart parts" } }, 0u, "there is no earlier area parts" },
    { "a field without its structure", { { "modules.txt", "State.late", "late" } }, 0u, "late is no field of a structure" },
    { "a use twice", { { "modules.txt", "circle first second function second_function one two\n", "circle first second function second_function one\ncircle first second function second_function two\n" } }, 0u, "this use has a line already, 28" },
    { "a word that isn't there", { { "modules.txt", "area high apart part", "aera high apart part" } }, 0u, "can't read this line" },
    { "a program twice", { { "modules.txt", BUSTER_MODULES_ONE BUSTER_MODULES_TWO, BUSTER_MODULES_ONE BUSTER_MODULES_TWO BUSTER_MODULES_ONE } }, 0u, "the program one is there twice" },
    { "a line `like` for no program", { { "modules.txt", BUSTER_MODULES_TWO, BUSTER_MODULES_TWO "like three one\n" } }, 0u, "there is no program three" },
    { "two lines `like` for one program", { { "modules.txt", BUSTER_MODULES_TWO, BUSTER_MODULES_TWO "like two one\nlike two one\n" } }, 0u, "there is such a line already for two" },
    { "no program", { { "modules.txt", BUSTER_MODULES_ONE BUSTER_MODULES_TWO, "" }, { "modules.txt", BUSTER_MODULES_WHY BUSTER_MODULES_CIRCLE, "" }, { "modules.txt", BUSTER_MODULES_WHY_HOOK BUSTER_MODULES_HOOK, "" } }, 0u, "modules.txt has no program, so there is nothing to check" },
};

// Two tables, each the fixture's own with some edits: the one before and the one now. A circle may only go, or leave a program.
// What `raw` says that a definition or a declaration gives. Each text begins at line 6 of first.c, and the names are Probe, probe
// or PROBE. Where two differ in what they give alone, everything else on their lines is the same.
typedef struct ModulesRole ModulesRole;
struct ModulesRole
{
    const char* text;
    const char* says; // all lines of `raw` for those names, without the program and the file
};

static const ModulesRole modules_roles[] = {
    { "static int probe(void) { return 1; }\n", "6-6 6 function body internal probe\n" },
    { "static int probe(void);\n", "6-6 6 function prototype internal probe\n" },
    { "int probe(void) { return 1; }\n", "6-6 6 function body external probe\n" },
    { "#pragma clang attribute push(__attribute__((internal_linkage)), apply_to = function)\nint probe(void) { return 1; }\n#pragma clang attribute pop\n", "7-7 7 function body internal probe\n" },
    { "static inline int probe(void) { return 1; }\n", "6-6 6 inline body internal probe\n" },
    { "_Thread_local int probe;\n", "6-6 6 table tentative external probe\n" },
    { "extern _Thread_local int probe;\n", "6-6 6 table extern external probe\n" },
    { "int probe = 3;\n", "6-6 6 table initialized external probe\n" },
    { "extern int probe = 3;\n", "6-6 6 table initialized external probe\n" },
    { "static int probe;\nstatic int probe = 3;\n", "6-6 6 table tentative internal probe\n7-7 7 table initialized internal probe\n" },
    { "struct Probe;\n", "6-6 6 type name internal Probe\n" },
    { "typedef struct Probe Probe;\nstruct Probe\n{\n    int one;\n};\n", "6-6 6 type name internal Probe\n6-6 6 type typedef internal Probe\n7-10 7 type body internal Probe\n" },
    { "struct Probe { int one; };\n_Static_assert(sizeof(struct Probe) == 4, \"one\");\n", "6-6 6 type body internal Probe\n7-7 0 type assertion internal Probe\n" },
    { "enum\n{\n    PROBE = 3,\n    OTHER,\n};\n", "6-10 6 type body internal PROBE\n" },
    { "typedef enum\n{\n    OTHER,\n} Probe;\n", "6-9 6 type body internal Probe\n6-9 9 type typedef internal Probe\n" },
    { "typedef int Probe;\n_Static_assert(sizeof(int) == 4, \"one\");\n", "6-6 6 type typedef internal Probe\n7-7 0 type assertion internal Probe\n" },
    { "#define PROBE 1\n", "6-6 6 macro text internal PROBE\n" },
    { "static int probe(void)\n{\n#define PROBE 1\n    return PROBE;\n}\n", "6-10 6 function body internal probe\n8-8 8 macro inside internal PROBE\n" },
};

typedef struct ModulesStep ModulesStep;
struct ModulesStep
{
    const char* what;
    ModulesEdit before[3];
    ModulesEdit now[3];
    uint32_t problems;
    const char* says;
};

static const ModulesStep modules_steps[] = {
    { "nothing new", { { 0 } }, { { 0 } }, 0u, NULL },
    { "a new circle", { { 0 } }, { { "modules.txt", BUSTER_MODULES_CIRCLE, BUSTER_MODULES_CIRCLE "circle first second function second_other one two\n" } }, 1u, "a new circle: first uses the function second_other of second, which it did not before in one two\n" },
    { "a new circle with a new reason", { { 0 } }, { { "modules.txt", BUSTER_MODULES_CIRCLE, BUSTER_MODULES_CIRCLE "because it is new\ncircle first second function second_other one two\n" } }, 1u, "a new circle: first uses the function second_other of second, which it did not before in one two\n" },
    { "a new hook", { { 0 } }, { { "modules.txt", BUSTER_MODULES_HOOK, BUSTER_MODULES_HOOK "because it is new\n" BUSTER_MODULES_MORE_HOOK } }, 0u, "a new hook: hooks uses the function base_function of base, which it did not before in one two, because it is new\n" },
    { "a new hook under an old reason", { { 0 } }, { { "modules.txt", BUSTER_MODULES_HOOK, BUSTER_MODULES_HOOK BUSTER_MODULES_MORE_HOOK } }, 1u, "a new hook without a new reason: hooks uses the function base_function of base, which it did not before in one two\n" },
    { "a new hook under a circle's old reason", { { 0 } }, { { "modules.txt", BUSTER_MODULES_CIRCLE BUSTER_MODULES_WHY_HOOK, BUSTER_MODULES_CIRCLE BUSTER_MODULES_MORE_HOOK BUSTER_MODULES_WHY_HOOK } }, 1u, "a new hook without a new reason: " },
    { "a hook in one more program", { { "modules.txt", "Base            one two", "Base            one" } }, { { 0 } }, 1u, "a hook in more programs without a new reason: hooks uses the type Base of base, which it did not before in two\n" },
    { "a hook in one more program, with a new reason", { { "modules.txt", "Base            one two", "Base            one" } }, { { "modules.txt", BUSTER_MODULES_WHY_HOOK, "because two has it now\n" } }, 0u, "a hook in more programs: hooks uses the type Base of base, which it did not before in two, because two has it now\n" },
    { "a hook with another reason", { { 0 } }, { { "modules.txt", BUSTER_MODULES_WHY_HOOK, "because somebody wrote it better\n" } }, 0u, NULL },
    { "a hook less", { { 0 } }, { { "modules.txt", BUSTER_MODULES_WHY_HOOK BUSTER_MODULES_HOOK, "" } }, 0u, NULL },
    { "a hook that becomes a circle", { { 0 } }, { BUSTER_MODULES_INSIDE }, 1u, "a new circle that was a hook: hooks uses the type Base of base, which it did not before in one two\n" },
    { "a circle that becomes a hook", { BUSTER_MODULES_INSIDE }, { { 0 } }, 1u, "a new hook that was a circle without a new reason: hooks uses the type Base of base, which it did not before in one two\n" },
    { "a circle that becomes a hook, with a new reason", { BUSTER_MODULES_INSIDE }, { { "modules.txt", BUSTER_MODULES_WHY_HOOK, "because it stands apart now\n" } }, 0u, "a new hook that was a circle: hooks uses the type Base of base, which it did not before in one two, because it stands apart now\n" },
    { "a new direction for hooks", { { 0 } }, { { "modules.txt", BUSTER_MODULES_HOOKS, "hooks part low high\n" } }, 1u, "a new direction between areas that were there: hooks may lead from part to high\n" },
    { "a direction less", { { "modules.txt", BUSTER_MODULES_HOOKS, "hooks part low high\n" } }, { { 0 } }, 0u, NULL },
    { "a direction to a new area", { { 0 } }, { { "modules.txt", BUSTER_MODULES_HOOKS, "area new\nhooks part low new\n" } }, 0u, "a new area: hooks may lead from part to new\n" },
    { "an area less before the others", { { "modules.txt", "area part apart low\n", "area gone\narea part apart low\n" } }, { { 0 } }, 0u, NULL },
    { "the areas under other names", { { "modules.txt", "area low\n", "area base\n" }, { "modules.txt", "area part apart low", "area part apart base" }, { "modules.txt", BUSTER_MODULES_HOOKS, "hooks part base\n" } }, { { 0 } }, 0u, "a new area: hooks may lead from part to low\n" },
    { "a circle in one more program", { { "modules.txt", "second_function one two", "second_function one" } }, { { 0 } }, 1u, "a circle in more programs: first uses the function second_function of second, which it did not before in two\n" },
    { "a circle in one program less", { { 0 } }, { { "modules.txt", "second_function one two", "second_function two" } }, 0u, NULL },
    { "the programs in another order", { { "modules.txt", "second_function one two", "second_function one" } }, { { "modules.txt", BUSTER_MODULES_ONE BUSTER_MODULES_TWO, BUSTER_MODULES_TWO BUSTER_MODULES_ONE }, { "modules.txt", "second_function one two", "second_function one" } }, 0u, NULL },
    { "the programs in another order, and the circle in the other one", { { "modules.txt", "second_function one two", "second_function one" } }, { { "modules.txt", BUSTER_MODULES_ONE BUSTER_MODULES_TWO, BUSTER_MODULES_TWO BUSTER_MODULES_ONE }, { "modules.txt", "second_function one two", "second_function two" } }, 1u, "which it did not before in two\n" },
    { "a new program", { { "modules.txt", BUSTER_MODULES_TWO, "" }, { "modules.txt", "second_function one two", "second_function one" }, { "modules.txt", "Base            one two", "Base            one" } }, { { 0 } }, 2u, "which it did not before in two\nmodules.txt:30: a hook in more programs without a new reason: hooks uses the type Base of base, which it did not before in two\n" },
    { "a new program that is like an old one", { { "modules.txt", BUSTER_MODULES_TWO, "" }, { "modules.txt", "second_function one two", "second_function one" }, { "modules.txt", "Base            one two", "Base            one" } }, { { "modules.txt", BUSTER_MODULES_TWO, BUSTER_MODULES_TWO "like two one\n" } }, 0u, NULL },
    { "a new program that is like one without the circle", { { "modules.txt", BUSTER_MODULES_TWO, "program three main.c -std=c17\n" }, { "modules.txt", "second_function one two", "second_function three" }, { "modules.txt", "Base            one two", "Base            one three" } }, { { "modules.txt", BUSTER_MODULES_TWO, BUSTER_MODULES_TWO "like two one\n" }, { "modules.txt", "second_function one two", "second_function two" } }, 1u, "which it did not before in two\n" },
    { "an old program that is like another one", { { "modules.txt", "second_function one two", "second_function one" } }, { { "modules.txt", BUSTER_MODULES_TWO, BUSTER_MODULES_TWO "like two one\n" } }, 1u, "which it did not before in two\n" },
};

// The command line, as a process of its own: its words behind `--table modules.txt`, its exit status and a part of what it
// writes. An @ stands for a table that isn't in the fixture.
typedef struct ModulesLine ModulesLine;
struct ModulesLine
{
    const char* words[6];
    int status;
    const char* says;
};

typedef enum ModulesOther
{
    MODULES_FEWER, // the circle is in one program less
    MODULES_NONE,  // and in none
    MODULES_BARE,  // there is no module
    MODULES_EMPTY, // one file with nothing in it is all
    MODULES_LOWER, // two modules, of which the later one uses a type of the earlier one, and that is all
    MODULES_ROUND, // the first module calls the other, with one reason for all of it
    MODULES_WAY,   // `base` alone reaches the system, in two of the areas
    MODULES_OTHERS,
} ModulesOther;

static const char* const modules_others[MODULES_OTHERS] = { "@fewer", "@none", "@bare", "@empty", "@lower", "@round", "@way" };

static const ModulesLine modules_lines[] = {
    { { "check" }, 0, " 0 problems\n" },
    { { "check", "--table", "." }, 2, "can't read the table .\n" },
    { { "--self-test", "/proc/self/fd" }, 2, "can't read the table modules.txt\n" },
    { { "check", "one" }, 0, " 0 problems\n" },
    { { "check", "--table", "@fewer" }, 1, "first uses the function second_function of second, which comes later or stands apart, in two\n" },
    { { "check", "--table", "@fewer", "one" }, 0, " 0 problems\n" },
    { { "check", "--table", "@fewer", "two", "one" }, 1, "which comes later or stands apart, in two\n" },
    { { "check", "--table", "@none" }, 1, "first uses the function second_function of second, which comes later or stands apart, in one two\n" },
    { { "check", "--table", "@bare" }, 2, " has no module, so there is nothing to check\n" },
    { { "check", "three" }, 2, "modules.txt has no program three\n" },
    { { "check", "one", "three" }, 2, "modules.txt has no program three\n" },
    { { "uses", "three" }, 2, "modules.txt has no program three\n" },
    { { "circles", "three" }, 2, "modules.txt has no program three\n" },
    { { "circles", "--table", "@round" }, 0,
      "because it calls all\ncircle entry      rest       function   first one\ncircle entry      rest       function   second one\ncircle entry      rest       function   third one\ncircle entry      rest       type       State one\n" },
    { { "check", "--table", "@round" }, 0, " 0 problems\n" },
    { { "circles", "--table", "@none" }, 0, " Base one two\ncircle first      second     function   second_function one two\n" }, // behind those that have a line
    { { "plant", "1", "1", "three" }, 2, "modules.txt has no program three\n" },
    { { "oracle", "1", "1", "one", "three" }, 2, "modules.txt has no program three\n" },
    { { "plant", "0", "1" }, 2, "0 is no number from 1 on\n" },
    { { "oracle", "1x", "1" }, 2, "1x is no number from 1 on\n" },
    { { "plant", "4294967296", "1" }, 2, "4294967296 is no number from 1 on\n" },
    { { "plant", "1" }, 2, "usage: " },
    { { "plant", "2", "1", "one" }, 0, "\nmodules: 0 failures\n" },
    { { "plant", "8", "1", "one" }, 0, "\nmodules: 0 failures\n" }, // among them LATE_ROW, which two later modules define
    { { "oracle", "1", "1", "one" }, 0, "\nmodules: 0 failures\n" },
    { { "plant", "2", "1", "--table", "@lower" }, 1, "nothing was planted both against the order and as allowed for the kind type, so this proves nothing about it\n" },
    { { "plant", "2", "1", "--table", "@empty" }, 1, "no use was swapped for another one\nmodules: 8 failures\n" },
    { { "oracle", "1", "1", "--table", "@empty" }, 1, "nothing was renamed for the kind table, so this proves nothing about it\nmodules: 7 failures\n" },
    { { "check", "--before", "modules.txt" }, 0, " 0 problems\n" },
    { { "check", "--before", "@fewer" }, 1, "a circle in more programs: first uses the function second_function of second, which it did not before in two\n" },
    { { "check", "--before" }, 2, "usage: " },
    { { "check", "--area", "low" }, 0, "modules: 4 modules of the area low in 2 programs: " },
    { { "check", "--area", "low", "--table", "@none" }, 1, ", 1 of them against the order, 0 lines #include between them, 1 problems\n" },
    { { "check", "--area", "high", "--table", "@none" }, 0, ", 0 of them against the order, 0 lines #include between them, 0 problems\n" },
    // Who may reach the system is a rule of the one module that may, so the check of its area says so of the others too.
    { { "check", "--table", "@way" }, 1, "main.c:19: main of entry reaches the system by the-instruction-syscall, which only base may, in one two\n" },
    { { "check", "--area", "low", "--table", "@way" }, 1, "main.c:19: main of entry reaches the system by the-instruction-syscall, which only base may, in one two\n" },
    { { "check", "--area", "high", "--table", "@way" }, 1, "main.c:19: main of entry reaches the system by the-instruction-syscall, which only base may, in one two\n" },
    { { "check", "--area", "part", "--table", "@way" }, 0, ", 0 problems\n" },
    { { "check", "--area", "lower" }, 2, "modules.txt has no area lower\n" },
    { { "check", "--area" }, 2, "usage: " },
    { { "uses", "--area", "low" }, 2, "usage: " },
    { { "check", "--befor", "modules.txt" }, 2, "usage: " },
    { { "uses", "--before", "modules.txt" }, 2, "usage: " },
    { { "state", "State" }, 0, "State.early state writes: reads: first\n" },
    { { "state", "State", "Nowhere" }, 2, "no program uses a field of a structure Nowhere\n" },
    { { "state" }, 2, "usage: " },
    { { "chek" }, 2, "usage: " },
    { { NULL }, 2, "usage: " },
};

// How far the oracle's two explanations go that read a text: from an error in line 1, what of the lines behind it may have none.
typedef struct ModulesSpan ModulesSpan;
struct ModulesSpan
{
    const char* text;
    uint32_t last;
    bool one_statement;
    bool skipped;
};

static const ModulesSpan modules_spans[] = {
    { "X\nfor (a; b; c)\n{\n    d;\n}\ne;\nf;\n", 2u, true, true },
    { "X\nfor (a; b; c)\n{\n    d;\n}\ne;\nf;\n", 5u, false, true },
    { "X\nfor (a; b; c)\n{\n    d;\n}\ne;\nf;\n", 6u, false, true },
    { "X\nfor (a; b; c)\n{\n    d;\n}\ne;\nf;\n", 7u, false, false },
    { "X\n    a();\nb;\n", 3u, false, false },
    { "X\n// a;\nb;\n", 3u, true, true },
    { "X\n}\nb;\n", 3u, false, false },
    { "a = X +\n    b;\nc;\n", 2u, true, false },
    { "a = X +\n    b;\nc;\n", 3u, false, false },
    { "Xa\nb;\n", 2u, true, false },
    { "X;\nb;\n", 2u, false, false },
};

// Puts a case's edits into memory. False if a text to replace isn't there exactly once.
static bool modules_edit(const ModulesCase* test)
{
    bool good = true;
    modules_memory_count = 0u;
    for (uint32_t e = 0u; e < 3u && test->edits[e].file != NULL; e += 1u)
    {
        const ModulesEdit* const edit = &test->edits[e];
        uint32_t f = 0u;
        while (f < modules_memory_count && strcmp(modules_memory[f].Filename, edit->file) != 0)
        {
            f += 1u;
        }
        const char* const text = f < modules_memory_count ? modules_memory[f].Contents : modules_read(edit->file);
        const char* const at = text != NULL ? strstr(text, edit->from) : NULL;
        const bool once = at != NULL && strstr(at + 1, edit->from) == NULL;
        good = good && once;
        if (once)
        {
            char* const changed = modules_text("%.*s%s%s", (int)(at - text), text, edit->to, at + strlen(edit->from));
            modules_memory[f] = (struct CXUnsavedFile){ .Filename = edit->file, .Contents = changed, .Length = strlen(changed) };
            modules_memory_count += f == modules_memory_count ? 1u : 0u;
        }
    }
    return good;
}

// The proofs have to notice a walk with a fault.
typedef enum ModulesFault ModulesFault;
enum ModulesFault
{
    MODULES_PLANT_BLIND,
    MODULES_SWAP_BLIND,
    MODULES_PLANT_INVENTS,
    MODULES_PLANT_LAST,
    MODULES_RENAME_BLIND,
    MODULES_RENAME_INVENTS,
    MODULES_FAULTS,
};

// What a proof says to a walk with a fault, and how many failures it counts.
static uint32_t modules_faulty(const ModulesTable* table, const char* root, ModulesFault fault, ModulesKind kind)
{
    const bool blind = fault == MODULES_PLANT_BLIND || fault == MODULES_SWAP_BLIND || fault == MODULES_RENAME_BLIND;
    const bool renames = fault == MODULES_RENAME_BLIND || fault == MODULES_RENAME_INVENTS;
    uint32_t failures = 0u;
    modules_invents = blind || fault == MODULES_PLANT_LAST ? BUSTER_MODULES_NONE : (uint32_t)kind;
    modules_blind = fault == MODULES_RENAME_BLIND ? (uint32_t)kind : BUSTER_MODULES_NONE;
    modules_last_alone = fault == MODULES_PLANT_LAST;
    if (blind)
    {
        // What is planted or swapped is drawn from the names in use, so the walk before that sees them all.
        FILE* from = NULL;
        if (!modules_ended(modules_start(table, root, 0u, NULL, 0u, &from)))
        {
            modules_die("%s can't be read", table->programs[0].name);
        }
        const ModulesTree tree = modules_tree(table, 0u, from);
        const ModulesField field = modules_field(table, root, 0u, &tree);
        ModulesRandom random = { .state = 1u };
        modules_blind = (uint32_t)kind;
        failures = renames ? modules_oracle(&field, &random, 8u) : fault == MODULES_PLANT_BLIND ? modules_plant(&field, &random, 1u) : modules_swap(&field, &random, 32u);
    }
    else
    {
        failures = modules_prove(table, root, renames, renames || fault == MODULES_PLANT_LAST ? 8u : 1u, 1u);
    }
    return failures;
}

static bool modules_test_proof(const ModulesTable* table, const char* root, ModulesFault fault, ModulesKind kind)
{
    static const char* const says[MODULES_FAULTS][2] = {
        [MODULES_PLANT_BLIND] = { ": not found: ", ": allowed, but not seen: " },
        [MODULES_SWAP_BLIND] = { ": NOT FOUND: ", ": NOT FOUND: " },
        [MODULES_PLANT_INVENTS] = { ": refused, but not planted: base uses ", "" },
        [MODULES_PLANT_LAST] = { ": not found: ", " uses the macro LATE_ROW of second, " },
        [MODULES_RENAME_BLIND] = { "  MISSED: ", "" },
        [MODULES_RENAME_INVENTS] = { "  NO ERROR: ", " at base.h:1\n" },
    };
    // A name can be swapped for another one only among fields, enumerators and macros, and only macros have two definitions.
    const bool swaps = kind == MODULES_FIELD || kind == MODULES_ENUMERATOR || kind == MODULES_MACRO;
    bool good = (fault == MODULES_SWAP_BLIND && !swaps) || (fault == MODULES_PLANT_LAST && kind != MODULES_MACRO);
    FILE* const answer = tmpfile();
    fflush(NULL);
    const pid_t child = answer != NULL && !good ? fork() : -1;
    if (child == 0)
    {
        dup2(fileno(answer), STDOUT_FILENO);
        const uint32_t failures = modules_faulty(table, root, fault, kind);
        _exit(fflush(stdout) == 0 && failures != 0u ? 0 : 1);
    }
    if (child > 0)
    {
        const bool noticed = modules_ended(child);
        fseek(answer, 0, SEEK_END);
        const size_t size = (size_t)ftell(answer);
        char* const text = calloc(size + 1u, 1u);
        rewind(answer);
        good = noticed && fread(text, 1u, size, answer) == size && strstr(text, says[fault][0]) != NULL && strstr(text, says[fault][1]) != NULL;
        if (!good)
        {
            printf("modules --self-test: FAIL: a walk that %s the kind %s: %s, and should say \"%s\" and \"%s\":\n%s", fault == MODULES_PLANT_INVENTS || fault == MODULES_RENAME_INVENTS ? "invents uses of" : fault == MODULES_PLANT_LAST ? "takes the last definition of" : "is blind for",
                   modules_kinds[kind], noticed ? "is noticed" : "isn't noticed", says[fault][0], says[fault][1], text);
        }
        free(text);
    }
    if (answer != NULL)
    {
        fclose(answer);
    }
    return good;
}

// A table that isn't in the fixture, as a file that a process started from here can read by its path.
static FILE* modules_other(ModulesOther other)
{
    char* const text = modules_read("modules.txt");
    FILE* const file = tmpfile();
    const char* const circle = text != NULL ? strstr(text, BUSTER_MODULES_WHY BUSTER_MODULES_CIRCLE) : NULL;
    bool good = file != NULL && circle != NULL;
    if (good && other == MODULES_BARE)
    {
        good = fputs(BUSTER_MODULES_ONE, file) != EOF;
    }
    else if (good && other == MODULES_EMPTY)
    {
        good = fputs("program one conditions.h -std=c17\narea low\nmodule state conditions.h\n", file) != EOF;
    }
    else if (good && other == MODULES_LOWER)
    {
        good = fputs("program one state.h -std=c17\narea low\nmodule base base.h\nmodule state state.h\n", file) != EOF;
    }
    else if (good && other == MODULES_ROUND)
    {
        good = fputs("program one main.c -std=c17\narea low\nmodule entry main.c stand_in.h\n"
                     "module rest conditions.h base.h state.h hooks.h first.c first_internal.h second.h second.c third.c\n"
                     "because it calls all\ncircle entry rest function second one\ncircle entry rest function first one\ncircle entry rest function third one\ncircle entry rest type State one\n",
                     file) != EOF;
    }
    else if (good && other == MODULES_WAY)
    {
        good = fprintf(file, "%s\nway base low high\ncalls getpid\n", text) > 0;
    }
    else if (good)
    {
        const char* const line = other == MODULES_FEWER ? BUSTER_MODULES_WHY "circle first second function second_function one\n" : "";
        good = fprintf(file, "%.*s%s%s", (int)(circle - text), text, line, circle + strlen(BUSTER_MODULES_WHY BUSTER_MODULES_CIRCLE)) > 0;
    }
    if (!good || fflush(file) != 0)
    {
        modules_die("can't write a table for the self-test");
    }
    free(text);
    return file;
}

// Runs this program for each of the lines.
static uint32_t modules_test_lines(uint32_t* checks)
{
    uint32_t failures = 0u;
    FILE* others[MODULES_OTHERS];
    char* paths[MODULES_OTHERS];
    for (uint32_t o = 0u; o < MODULES_OTHERS; o += 1u)
    {
        others[o] = modules_other((ModulesOther)o);
        paths[o] = modules_text("/proc/self/fd/%d", fileno(others[o]));
    }
    for (uint32_t c = 0u; c < sizeof(modules_lines) / sizeof(modules_lines[0]); c += 1u)
    {
        const ModulesLine* const line = &modules_lines[c];
        const char* words[12] = { "modules", "--table", "modules.txt" };
        // --self-test takes only a directory. Its entries here are file descriptors, never modules.txt.
        const uint32_t first = line->words[0] != NULL && strcmp(line->words[0], "--self-test") == 0 ? 1u : 3u;
        char message[8192] = "";
        for (uint32_t w = 0u; w < 6u && line->words[w] != NULL; w += 1u)
        {
            words[first + w] = line->words[w];
            for (uint32_t o = 0u; o < MODULES_OTHERS; o += 1u)
            {
                words[first + w] = strcmp(line->words[w], modules_others[o]) == 0 ? paths[o] : words[first + w];
            }
        }
        FILE* const said = tmpfile();
        fflush(NULL);
        const pid_t child = said != NULL ? fork() : -1;
        if (child == 0)
        {
            dup2(fileno(said), STDOUT_FILENO);
            dup2(fileno(said), STDERR_FILENO);
            execv("/proc/self/exe", (char* const*)words);
            _exit(127);
        }
        int status = 0;
        const bool ended = child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status);
        if (said != NULL)
        {
            rewind(said);
            message[fread(message, 1u, sizeof(message) - 1u, said)] = '\0';
            fclose(said);
        }
        *checks += 1u;
        if (!ended || WEXITSTATUS(status) != line->status || strstr(message, line->says) == NULL)
        {
            failures += 1u;
            printf("modules --self-test: FAIL: modules");
            for (uint32_t w = 0u; w < 6u && line->words[w] != NULL; w += 1u)
            {
                printf(" %s", line->words[w]);
            }
            printf(": exit status %d for %d, and should say \"%s\":\n%s", ended ? WEXITSTATUS(status) : -1, line->status, line->says, message);
        }
    }
    for (uint32_t o = 0u; o < MODULES_OTHERS; o += 1u)
    {
        fclose(others[o]);
        free(paths[o]);
    }
    return failures;
}

// Wants the programs that the command line names, or all of them if it names none.
static void modules_want(ModulesTable* table, const char* const* names, uint32_t count)
{
    for (uint32_t p = 0u; count != 0u && p < table->program_count; p += 1u)
    {
        table->programs[p].wanted = false;
    }
    for (uint32_t n = 0u; n < count; n += 1u)
    {
        const uint32_t program = modules_program(table, names[n]);
        if (program == BUSTER_MODULES_NONE)
        {
            modules_die("%s has no program %s", table->path, names[n]);
        }
        table->programs[program].wanted = true;
    }
}

// The lines of `raw` about definitions in first.c that are called Probe in any case, without the program and the file.
static char* modules_role_lines(const char* printed)
{
    char* said = NULL;
    size_t length = 0u;
    FILE* const out = open_memstream(&said, &length);
    const char* const start = "one first.c ";
    for (const char* line = printed; *line != '\0'; line = strchr(line, '\n') + 1)
    {
        uint32_t first = 0u;
        uint32_t last = 0u;
        char words[4][64] = { 0 };
        char name[64] = "";
        const bool own = strncmp(line, start, strlen(start)) == 0;
        const bool item = own && sscanf(line + strlen(start), "%u-%u %63s %63s %63s %63s %63s", &first, &last, words[0], words[1], words[2], words[3], name) == 7;
        if (item && strcasecmp(name, "probe") == 0)
        {
            fprintf(out, "%u-%u %s %s %s %s %s\n", first, last, words[0], words[1], words[2], words[3], name);
        }
    }
    fclose(out);
    return said;
}

static uint32_t modules_self_test(const char* directory)
{
    const char* const path = "modules.txt";
    uint32_t failures = 0u;
    uint32_t checks = 0u;
    if (chdir(directory) != 0)
    {
        modules_die("there is no directory %s", directory);
    }
    char* const root = realpath(".", NULL);
    modules_memory = calloc(4u, sizeof(struct CXUnsavedFile));
    const uint32_t count = sizeof(modules_cases) / sizeof(modules_cases[0]);
    for (uint32_t c = 0u; c < count; c += 1u)
    {
        const ModulesCase* const test = &modules_cases[c];
        char* said = NULL;
        size_t length = 0u;
        const bool edited = modules_edit(test);
        const ModulesTable table = modules_table_text(path, modules_memory_text(path));
        ModulesUses uses = modules_uses(&table, root, MODULES_ACROSS);
        modules_out = open_memstream(&said, &length);
        const uint32_t problems = modules_judge(&table, &uses, false);
        fclose(modules_out);
        modules_out = stdout;
        checks += 1u;
        if (!edited || problems != test->problems || (test->says != NULL && strstr(said, test->says) == NULL))
        {
            failures += 1u;
            printf("modules --self-test: FAIL: %s: %s%u problems for %u, and should say \"%s\":\n%s", test->what, edited ? "" : "the text to replace isn't there once; ", problems, test->problems,
                   test->says != NULL ? test->says : "", said);
        }
        free(said);
    }
    for (uint32_t c = 0u; c < sizeof(modules_steps) / sizeof(modules_steps[0]); c += 1u)
    {
        const ModulesStep* const step = &modules_steps[c];
        ModulesTable tables[2];
        bool edited = true;
        for (uint32_t now = 0u; now < 2u; now += 1u)
        {
            ModulesCase test = { 0 };
            memcpy(test.edits, now == 0u ? step->before : step->now, sizeof(test.edits));
            edited = modules_edit(&test) && edited;
            tables[now] = modules_table_text(path, modules_memory_text(path));
        }
        char* said = NULL;
        size_t length = 0u;
        modules_out = open_memstream(&said, &length);
        const uint32_t problems = modules_longer(&tables[1], &tables[0]);
        fclose(modules_out);
        modules_out = stdout;
        checks += 1u;
        if (!edited || problems != step->problems || (step->says != NULL && strstr(said, step->says) == NULL))
        {
            failures += 1u;
            printf("modules --self-test: FAIL: %s, after another table: %s%u problems for %u, and should say \"%s\":\n%s", step->what, edited ? "" : "the text to replace isn't there once; ", problems,
                   step->problems, step->says != NULL ? step->says : "", said);
        }
        free(said);
    }
    for (uint32_t c = 0u; c < sizeof(modules_tables) / sizeof(modules_tables[0]); c += 1u)
    {
        const bool edited = modules_edit(&modules_tables[c]);
        char message[1024] = "";
        FILE* const said = tmpfile();
        fflush(NULL);
        const pid_t child = said != NULL ? fork() : -1;
        if (child == 0)
        {
            dup2(fileno(said), STDERR_FILENO);
            (void)modules_table_text(path, modules_memory_text(path));
            _exit(0);
        }
        int status = 0;
        const bool refused = child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 2;
        if (said != NULL)
        {
            rewind(said);
            message[fread(message, 1u, sizeof(message) - 1u, said)] = '\0';
            fclose(said);
        }
        checks += 1u;
        if (!edited || !refused || strstr(message, modules_tables[c].says) == NULL)
        {
            failures += 1u;
            printf("modules --self-test: FAIL: a table with %s %s and should be refused with \"%s\": %s\n", modules_tables[c].what, refused ? "is refused" : "is read", modules_tables[c].says, message);
        }
    }
    for (uint32_t c = 0u; c < sizeof(modules_writings) / sizeof(modules_writings[0]); c += 1u)
    {
        const ModulesWriting* const writing = &modules_writings[c];
        char* const text = modules_text("%s%s\n", writing->top ? "" : "    ", writing->text);
        const ModulesCase test = { .edits = { { "first.c", writing->top ? "// top\n" : "    // here\n", text } } };
        const bool edited = modules_edit(&test);
        const ModulesTable table = modules_table(path);
        const ModulesUses uses = modules_uses(&table, root, MODULES_ALL);
        const uint32_t user = modules_find(&table, "first");
        bool found = false;
        bool writes = false;
        for (uint32_t i = 0u; i < uses.count; i += 1u)
        {
            const ModulesUse* const use = &uses.items[i];
            const bool same = use->user == user && use->kind == MODULES_FIELD && strcmp(use->name, writing->field) == 0;
            found = found || same;
            writes = writes || (same && use->writes);
        }
        checks += 1u;
        if (!edited || !found || writes != writing->writes)
        {
            failures += 1u;
            printf("modules --self-test: FAIL: %s: `%s` %s %s\n", writing->what, writing->text, !found ? "doesn't name" : writes ? "writes" : "doesn't write", writing->field);
        }
        free(text);
    }
    for (uint32_t c = 0u; c < sizeof(modules_roles) / sizeof(modules_roles[0]); c += 1u)
    {
        const ModulesCase test = { .edits = { { "first.c", "// top\n", modules_roles[c].text } } };
        const bool edited = modules_edit(&test);
        const char* const only[] = { "one" };
        ModulesTable table = modules_table(path);
        modules_want(&table, only, 1u);
        char* printed = NULL;
        size_t length = 0u;
        modules_out = open_memstream(&printed, &length);
        (void)modules_uses(&table, root, MODULES_RAW);
        fclose(modules_out);
        modules_out = stdout;
        char* const said = modules_role_lines(printed);
        checks += 1u;
        if (!edited || strcmp(said, modules_roles[c].says) != 0)
        {
            failures += 1u;
            printf("modules --self-test: FAIL: raw says of\n%s%sand should say\n%s", modules_roles[c].text, said, modules_roles[c].says);
        }
        free(said);
        free(printed);
    }
    for (uint32_t c = 0u; c < sizeof(modules_spans) / sizeof(modules_spans[0]); c += 1u)
    {
        const ModulesSpan* const span = &modules_spans[c];
        const bool one_statement = modules_one_statement(span->text, 1u, span->last);
        const bool skipped = modules_skipped(span->text, 1u, span->last, "X");
        checks += 1u;
        if (one_statement != span->one_statement || skipped != span->skipped)
        {
            failures += 1u;
            printf("modules --self-test: FAIL: line %u is%s in one statement with line 1, and is%s skipped behind it:\n%s", span->last, one_statement ? "" : "n't", skipped ? "" : "n't", span->text);
        }
    }
    failures += modules_test_lines(&checks);
    // The proofs on the fixture itself, and what the other commands print of it.
    modules_memory_count = 0u;
    const ModulesTable table = modules_table(path);
    const ModulesUses across = modules_uses(&table, root, MODULES_ACROSS);
    const ModulesUses all = modules_uses(&table, root, MODULES_ALL);
    char* printed = NULL;
    size_t printed_length = 0u;
    modules_out = open_memstream(&printed, &printed_length);
    fputs("== circles\n", modules_out);
    modules_print_circles(&table, &across);
    fputs("== offers\n", modules_out);
    modules_print_offers(&table, &across);
    fputs("== state State Base\n", modules_out);
    modules_print_state(&table, &all, "State");
    modules_print_state(&table, &all, "Base");
    fputs("== summary\n", modules_out);
    modules_print_summary(&table, &across);
    fputs("== uses\n", modules_out);
    modules_print_uses(&table, &across);
    fclose(modules_out);
    modules_out = stdout;
    char* const expected = modules_read("expected.txt");
    checks += 1u;
    if (expected == NULL || strcmp(expected, printed) != 0)
    {
        failures += 1u;
        printf("modules --self-test: FAIL: the commands print something else than expected.txt:\n%s", printed);
    }
    free(expected);
    free(printed);
    fflush(stdout);
    failures += modules_prove(&table, root, false, 2u, 1u);
    failures += modules_prove(&table, root, true, UINT32_MAX, 1u); // every name
    for (uint32_t fault = 0u; fault < MODULES_FAULTS; fault += 1u)
    {
        for (uint32_t kind = 0u; kind < MODULES_KINDS; kind += 1u)
        {
            checks += 1u;
            failures += modules_test_proof(&table, root, (ModulesFault)fault, (ModulesKind)kind) ? 0u : 1u;
        }
    }
    printf("modules --self-test: %u cases, %u failures\n", checks, failures);
    free(root);
    return failures;
}

// ---------------------------------------------------------------------------
// Main
// ---------------------------------------------------------------------------

typedef enum ModulesCommand
{
    MODULES_CHECK,
    MODULES_PRINT_USES,
    MODULES_OFFERS,
    MODULES_SUMMARY,
    MODULES_CIRCLES,
    MODULES_PRINT_RAW,
    MODULES_STATE,
    MODULES_PLANT,
    MODULES_ORACLE,
    MODULES_COMMANDS,
} ModulesCommand;

static const char* const modules_commands[MODULES_COMMANDS] = { "check", "uses", "offers", "summary", "circles", "raw", "state", "plant", "oracle" };

// A whole number of the command line, from 1 on.
static uint32_t modules_number(const char* word)
{
    char* end = NULL;
    errno = 0;
    const unsigned long long number = strtoull(word, &end, 10);
    if (!isdigit((unsigned char)word[0]) || *end != '\0' || errno != 0 || number == 0u || number > UINT32_MAX)
    {
        modules_die("%s is no number from 1 on", word);
    }
    return (uint32_t)number;
}

// Runs a command on the tree of the working directory. How many problems it found.
static uint32_t modules_run(ModulesCommand command, const char* const* words, uint32_t count, const char* table_path, const char* builds_path, const char* before_path, const char* area, bool as_is)
{
    char* const root = realpath(".", NULL);
    ModulesTable table = modules_table_with(table_path, builds_path);
    table.as_is = as_is;
    table.only = area != NULL ? modules_area(&table, area) : BUSTER_MODULES_NONE;
    if (area != NULL && table.only == BUSTER_MODULES_NONE)
    {
        modules_die("%s has no area %s", table_path, area);
    }
    uint32_t problems = 0u;
    if (command == MODULES_PLANT || command == MODULES_ORACLE)
    {
        modules_want(&table, words + 2, count - 2u);
        problems = modules_prove(&table, root, command == MODULES_ORACLE, modules_number(words[0]), modules_number(words[1]));
    }
    else
    {
        if (command != MODULES_STATE)
        {
            modules_want(&table, words, count);
        }
        const ModulesUses uses = modules_uses(&table, root, command == MODULES_PRINT_RAW ? MODULES_RAW : command == MODULES_STATE ? MODULES_ALL : MODULES_ACROSS);
        switch (command)
        {
            case MODULES_CHECK:
                problems = modules_judge(&table, &uses, false);
                if (before_path != NULL)
                {
                    const ModulesTable before = modules_table(before_path);
                    problems += modules_longer(&table, &before);
                }
                break;
            case MODULES_PRINT_USES:
                modules_print_uses(&table, &uses);
                break;
            case MODULES_OFFERS:
                modules_print_offers(&table, &uses);
                break;
            case MODULES_SUMMARY:
                modules_print_summary(&table, &uses);
                break;
            case MODULES_CIRCLES:
                modules_print_circles(&table, &uses);
                break;
            case MODULES_STATE:
                for (uint32_t w = 0u; w < count; w += 1u)
                {
                    modules_print_state(&table, &uses, words[w]);
                }
                break;
            default:
                break; // `raw` has printed each program as it was read
        }
    }
    free(root);
    return problems;
}

// Reads the words of any command but the self-test and runs it. The exit status.
static int modules_command(int argc, char** argv)
{
    const char* table_path = "src/buster/tools/ci/modules.txt";
    const char* before_path = NULL;
    const char* builds_path = NULL;
    const char* area = NULL;
    const char** const words = calloc((size_t)argc + 1u, sizeof(char*));
    uint32_t count = 0u;
    ModulesCommand command = MODULES_COMMANDS;
    bool as_is = false;
    bool good = words != NULL;
    for (int i = 1; good && i < argc; i += 1)
    {
        const char* const word = argv[i];
        const char* const value = i + 1 < argc ? argv[i + 1] : NULL;
        const bool takes_value = strcmp(word, "--table") == 0 || strcmp(word, "--root") == 0 || strcmp(word, "--before") == 0 || strcmp(word, "--builds") == 0 || strcmp(word, "--area") == 0;
        if (takes_value)
        {
            good = value != NULL;
            table_path = good && word[2] == 't' ? value : table_path;
            before_path = good && strcmp(word, "--before") == 0 ? value : before_path;
            builds_path = good && strcmp(word, "--builds") == 0 ? value : builds_path;
            area = good && word[2] == 'a' ? value : area;
            if (good && word[2] == 'r' && chdir(value) != 0)
            {
                modules_die("there is no directory %s", value);
            }
            i += 1;
        }
        else if (strcmp(word, "--as-is") == 0)
        {
            as_is = true;
        }
        else if (command == MODULES_COMMANDS)
        {
            command = MODULES_CHECK;
            while (command < MODULES_COMMANDS && strcmp(modules_commands[command], word) != 0)
            {
                command += 1;
            }
            good = command != MODULES_COMMANDS;
        }
        else
        {
            // An option that doesn't exist is no name.
            good = word[0] != '-';
            words[count] = word;
            count += 1u;
        }
    }
    const uint32_t least = command == MODULES_PLANT || command == MODULES_ORACLE ? 2u : command == MODULES_STATE ? 1u : 0u;
    good = good && command != MODULES_COMMANDS && count >= least && ((before_path == NULL && area == NULL) || command == MODULES_CHECK);
    int result = 2;
    if (!good)
    {
        fputs("usage: modules check [--before TABLE] [--area NAME] [PROGRAM...]\n"
              "       modules uses | offers | summary | circles | raw [PROGRAM...]\n"
              "       modules state STRUCTURE...\n"
              "       modules plant|oracle COUNT SEED [PROGRAM...]\n"
              "       modules --self-test DIR\n"
              "each but the last with [--table FILE] [--builds FILE] [--root DIR] [--as-is]\n",
              stderr);
    }
    else
    {
        const uint32_t problems = modules_run(command, words, count, table_path, builds_path, before_path, area, as_is);
        result = problems == 0u ? 0 : 1;
    }
    free(words);
    return result;
}

int main(int argc, char** argv)
{
    int result = 1;
    modules_out = stdout;
    if (argc == 3 && strcmp(argv[1], "--self-test") == 0)
    {
        result = modules_self_test(argv[2]) == 0u ? 0 : 1;
    }
    else
    {
        result = modules_command(argc, argv);
    }
    return result;
}
