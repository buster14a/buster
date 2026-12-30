// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Moves what is in a repository to its new places, by lists that are committed with it (#6269, docs/structure.md, "How files move";
// docs/modules.md, "How definitions move"; docs/commands/restructure.md):
//
//   restructure apply [--staged] [ROOT]      moves the tracked files by the map and writes the new names into the texts, then moves the definitions by
//                                            the list of names, in the working tree and in the index. A list that is only staged is applied with
//                                            --staged, which puts it in force
//   restructure check [ROOT]                 fails on a tracked file or a definition in a place that it has left
//   restructure merge COMMIT                 merges COMMIT into a branch that is from before a move which COMMIT has
//   restructure account OLD-ROOT OLD-LIST NEW-ROOT NEW-LIST
//                                            whether each definition is there again, once, where it belongs: the lists are `modules raw`'s, of the tree
//                                            before the move and after it
//   restructure cut FILE                     the pieces of a file, for whoever writes a list of names
//   restructure --self-test                  small repositories, with one of each case
//
//   --map FILE, --names FILE                 other lists than those beside this file
//   --place NAME=FILE                        where a definition goes that the list has no place for
//
// The map (restructure.map beside this file) has a rule on each line. A `*` stands for any text, once a rule. At the end that is
// all below a directory. With something behind it, it's files of that one directory, so that a directory below stays together:
//
//   file OLD NEW    where a file goes. The first rule that fits counts. A NEW of `?` says that it can't stay, and that its
//                   place has to be chosen by hand
//   dir OLD NEW     what a directory is called in texts, where its files went to more than one
//   word OLD NEW    a name in texts, such as a program's
//   keep FILE       a text that keeps its old names, by its new place
//   edit FILE       a sample whose text gets the new ones. Every other sample keeps each byte
//
// In a text, a path of the repository becomes the new one, whatever stands before it (`$root/`, `../`, a link to main). A file's
// name without its directory becomes the new path below src/buster/ or src/, but only if the name itself has changed. An
// #include with quotes stays relative to its file, or takes angle brackets where the file has others and the way would lead
// through `..`. A link to a commit keeps its path, and so does another repository's. A sample is data: a path or a
// program's name in it can be what a test is about. So only those that the map names are changed, and there a file's name without its directory
// stays, since it can be the sample's own. A comment or a paragraph of Markdown that grows past its width is wrapped, but for
// commands and rows of a table in a comment. Where no file moves, no text changes.
//
// The list of names (restructure.names) takes files of C apart. `staged` in its first line keeps it out of force. In a pattern each * stands for any
// characters, and the first line of a kind that fits a name counts:
//
//   file FILE              the lines behind it are about this old file
//   to FILE PATTERN...     where definitions go: a function's body, an object, and anything else that no header has
//   in FILE PATTERN...     the header that declares them, and has the types, the macros and the inline functions among them. What it declares is no
//                          longer `static` where it is defined
//   state FILE PATTERN...  where objects go instead of `to`
//   gone PATTERN...        what is made by hand in another place
//   decide MACRO=NUMBER [NAME=NUMBER...]
//                          an #if about MACRO goes, and the branch stays that these values choose. A `-` instead of a number says that nobody defines it.
//                          Each line is about one macro
//   means MACRO static     MACRO stands for `static`, and goes: a definition or a declaration has `static` in its place, or nothing if a header declares it
//   means MACRO inline     MACRO stands for `static inline`, with attributes, and stays
//   declare WORD [WORD]    a word of a definition that its new declaration has otherwise, or not at all
//   size NAME=NUMBER...    how many elements the declaration of a table says that its definition leaves to be counted. clang holds one against the other
//   include FILE...        what an #include of the old file becomes
//   new FILE               how a new file begins: the lines behind it that start with `| `
//   hand PATTERN REASON    a definition that has changed by hand since, for `account`
//   unseen PATTERN REASON  one that no build has
//   outside PATTERN REASON one that something else than C defines
//   without PROGRAM NAME... definitions of the old file that a program, by its name in clang's lists, no longer has. Each by its whole name
//   units PROGRAM...       a program that has other units after the move, by what stands before the `/` in their names in clang's lists. What its units have
//                          counts together, and once. This line stands in front of the first `file`
//
// A piece is a definition or a directive with what stands in front of it. A comment goes with what stands behind it, one in front of an #if with the
// #if, and the conditions around a piece are repeated around it. What has no place, such as an old file's first lines, is dropped, and `apply` prints it.
//
// `apply` changes nothing before it has seen that all can go well: each tracked file is there, and at each new place there is nothing, whether Git
// knows it, ignores it or not, and no directory above a file is a link. The same holds for `merge`. It names each mention of a directory that has no name of its own any more, and each sample that keeps old names, and leaves them. `merge` names those alone that the
// branch has brought.
//
// `merge` exists because a plain merge has a conflict wherever main edited a line by hand that a move also changes. It moves
// the branch and the commit that it started from, each by itself, and merges with these two: so only what the branch itself
// has changed meets main. The result is an ordinary merge, and an ordinary conflict where there is one. A change to text that the move drops can't come
// along: then it says which, and changes nothing.
//
// Exit status: 0 done, 1 when `check`, `account` or the self-test finds something or `merge` leaves conflicts, 2 on a wrong use or a
// command that fails.
//
// Layout: Text and Slice; git; Map; Tree (the tracked files and their moves); Rewrite (runs of a path's characters, includes,
// lines, wrapping); apply; check; Code (a file of C as pieces, and the conditions that a move decides); Names (the list, and where a name goes); Output
// (new files); the move of definitions; account; merge; the self-test; main. It stands alone, so that a branch can take it out of main by
// itself. It is CI tooling outside the compile path and has no vector path.

#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

// A line may be this wide after a change, or as wide as it was before.
#define BUSTER_RESTRUCTURE_WIDTH 120u

// ---------------------------------------------------------------------------
// Texts. Nothing is freed: the tool ends when its work is done.
// ---------------------------------------------------------------------------

typedef struct Slice Slice;
struct Slice
{
    const char* bytes;
    size_t length;
};

typedef struct Text Text;
struct Text
{
    char* bytes;
    size_t length;
    size_t capacity;
};

__attribute__((noreturn, format(printf, 1, 2))) static void die(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    fprintf(stderr, "restructure: ");
    vfprintf(stderr, format, arguments);
    fprintf(stderr, "\n");
    va_end(arguments);
    exit(2);
}

static void* grown(void* items, size_t* capacity, size_t needed, size_t size)
{
    if (needed > *capacity)
    {
        *capacity = needed * 2u;
        items = realloc(items, *capacity * size);
        if (items == NULL)
        {
            die("out of memory");
        }
    }
    return items;
}

static void text_add(Text* text, const char* bytes, size_t length)
{
    text->bytes = grown(text->bytes, &text->capacity, text->length + length + 1u, 1u);
    if (length != 0u)
    {
        memcpy(text->bytes + text->length, bytes, length);
    }
    text->length += length;
    text->bytes[text->length] = 0;
}

__attribute__((format(printf, 1, 2))) static char* formatted(const char* format, ...)
{
    char* text = NULL;
    va_list arguments;
    va_start(arguments, format);
    if (vasprintf(&text, format, arguments) < 0)
    {
        die("out of memory");
    }
    va_end(arguments);
    return text;
}

static Slice slice_of(const char* text)
{
    return (Slice){ .bytes = text, .length = strlen(text) };
}

static Slice slice_from(Slice text, size_t start)
{
    return (Slice){ .bytes = text.bytes + start, .length = text.length - start };
}

static Slice slice_first(Slice text, size_t length)
{
    return (Slice){ .bytes = text.bytes, .length = length };
}

static bool slice_starts(Slice text, Slice start)
{
    return text.length >= start.length && (start.length == 0u || memcmp(text.bytes, start.bytes, start.length) == 0);
}

static bool slice_ends(Slice text, Slice end)
{
    return text.length >= end.length && (end.length == 0u || memcmp(text.bytes + text.length - end.length, end.bytes, end.length) == 0);
}

static int slice_compare(Slice a, Slice b)
{
    const size_t shorter = a.length < b.length ? a.length : b.length;
    const int order = shorter != 0u ? memcmp(a.bytes, b.bytes, shorter) : 0;
    return order != 0 ? order : (a.length > b.length) - (a.length < b.length);
}

static char* slice_text(Slice slice)
{
    return formatted("%.*s", (int)slice.length, slice.bytes);
}

// Takes the next line off `rest`, without its newline; false at the end.
static bool slice_line(Slice* rest, Slice* line)
{
    const bool has = rest->length != 0u;
    if (has)
    {
        const char* newline = memchr(rest->bytes, '\n', rest->length);
        *line = slice_first(*rest, newline != NULL ? (size_t)(newline - rest->bytes) : rest->length);
        *rest = slice_from(*rest, line->length + (newline != NULL ? 1u : 0u));
    }
    return has;
}

static size_t slice_spaces(Slice text)
{
    size_t count = 0u;
    while (count < text.length && (text.bytes[count] == ' ' || text.bytes[count] == '\t'))
    {
        count += 1u;
    }
    return count;
}

static bool file_read(const char* path, Text* text)
{
    FILE* file = fopen(path, "rb");
    *text = (Text){ 0 };
    bool good = file != NULL;
    size_t count = 1u;
    while (good && count != 0u)
    {
        text->bytes = grown(text->bytes, &text->capacity, text->length + 65536u + 1u, 1u);
        count = fread(text->bytes + text->length, 1u, 65536u, file);
        text->length += count;
    }
    if (file != NULL)
    {
        good = good && ferror(file) == 0;
        fclose(file);
        text->bytes[text->length] = 0;
    }
    return good;
}

static void make_directories(const char* path)
{
    char* parent = formatted("%s", path);
    for (char* slash = strchr(parent + 1, '/'); slash != NULL; slash = strchr(slash + 1, '/'))
    {
        *slash = 0;
        if (mkdir(parent, 0777) != 0 && errno != EEXIST)
        {
            die("can't make %s: %s", parent, strerror(errno));
        }
        *slash = '/';
    }
}

// The new text is written beside the file and takes its place once all of it is there. So the old one stays whole if the disk is full, and a hard link
// to it, maybe from another checkout, keeps its bytes.
static void file_write(const char* path, Slice bytes, mode_t mode)
{
    make_directories(path);
    const char* slash = strrchr(path, '/');
    char* const beside = formatted("%.*s.restructure-XXXXXX", slash != NULL ? (int)(slash + 1 - path) : 0, path);
    const int descriptor = mkstemp(beside);
    FILE* const file = descriptor >= 0 ? fdopen(descriptor, "wb") : NULL;
    bool written = file != NULL && fwrite(bytes.bytes, 1u, bytes.length, file) == bytes.length && fchmod(descriptor, mode) == 0;
    // What is left in the buffer can fail here.
    written = file != NULL && fclose(file) == 0 && written;
    written = written && rename(beside, path) == 0;
    if (!written)
    {
        const int error = errno;
        if (descriptor >= 0)
        {
            unlink(beside);
        }
        die("can't write %s: %s. It is as it was", path, strerror(error));
    }
}

// ---------------------------------------------------------------------------
// Git
// ---------------------------------------------------------------------------

// Runs a command of git in `root` with `input`, and takes what it prints. Returns its exit status.
static int git_run(const char* root, Slice input, Text* output, char* const* arguments)
{
    char* command[32] = { "git", "-C", (char*)root };
    size_t count = 3u;
    for (size_t i = 0u; arguments[i] != NULL; i += 1u)
    {
        if (count + 1u == sizeof(command) / sizeof(command[0]))
        {
            die("a command of git is too long");
        }
        command[count] = arguments[i];
        count += 1u;
    }
    // A file takes the input, so that a command that prints before it has read all can't block this one.
    FILE* source = tmpfile();
    int pipes[2];
    if (source == NULL || fwrite(input.bytes, 1u, input.length, source) != input.length || fflush(source) != 0 || lseek(fileno(source), 0, SEEK_SET) != 0 || pipe2(pipes, O_CLOEXEC) != 0)
    {
        die("can't start git");
    }
    const pid_t child = fork();
    if (child == 0)
    {
        dup2(fileno(source), 0);
        dup2(pipes[1], 1);
        execvp(command[0], command);
        _exit(127);
    }
    close(pipes[1]);
    *output = (Text){ 0 };
    text_add(output, "", 0u);
    char buffer[65536];
    ssize_t got = 1;
    while (got > 0)
    {
        got = read(pipes[0], buffer, sizeof(buffer));
        text_add(output, buffer, got > 0 ? (size_t)got : 0u);
    }
    close(pipes[0]);
    fclose(source);
    int status = 0;
    if (child < 0 || waitpid(child, &status, 0) != child || !WIFEXITED(status) || WEXITSTATUS(status) == 127)
    {
        die("can't run git %s", arguments[0]);
    }
    return WEXITSTATUS(status);
}

#define git_status(root, output, ...) git_run((root), (Slice){ 0 }, (output), (char*[]){ __VA_ARGS__, NULL })

// The same for a command that has to succeed. Returns its output without the last newline.
static char* git_checked(const char* root, Slice input, char* const* arguments)
{
    Text output;
    const int status = git_run(root, input, &output, arguments);
    if (status != 0)
    {
        die("git %s failed (exit %d)", arguments[0], status);
    }
    if (output.length != 0u && output.bytes[output.length - 1u] == '\n')
    {
        output.bytes[output.length - 1u] = 0;
    }
    return output.bytes;
}

#define git(root, ...) git_checked((root), (Slice){ 0 }, (char*[]){ __VA_ARGS__, NULL })

// ---------------------------------------------------------------------------
// The map
// ---------------------------------------------------------------------------

typedef enum RuleKind
{
    RULE_FILE,
    RULE_DIRECTORY,
    RULE_WORD,
    RULE_KEEP,
    RULE_EDIT,
    RULE_KINDS,
} RuleKind;

static const char* const rule_kinds[RULE_KINDS] = { "file", "dir", "word", "keep", "edit" };

typedef struct Rule Rule;
struct Rule
{
    RuleKind kind;
    Slice old;
    Slice new;
};

typedef struct Map Map;
struct Map
{
    Rule* rules;
    size_t count;
    size_t capacity;
};

static Slice next_word(Slice* rest)
{
    *rest = slice_from(*rest, slice_spaces(*rest));
    size_t length = 0u;
    while (length < rest->length && rest->bytes[length] != ' ' && rest->bytes[length] != '\t')
    {
        length += 1u;
    }
    const Slice word = slice_first(*rest, length);
    *rest = slice_from(*rest, length);
    return word;
}

static size_t count_stars(Slice text)
{
    size_t count = 0u;
    for (size_t i = 0u; i < text.length; i += 1u)
    {
        count += text.bytes[i] == '*' ? 1u : 0u;
    }
    return count;
}

static Map map_read(Slice text, const char* name)
{
    Map map = { 0 };
    size_t number = 0u;
    for (Slice line; slice_line(&text, &line);)
    {
        number += 1u;
        const Slice kind = next_word(&line);
        if (kind.length != 0u && kind.bytes[0] != '#')
        {
            Rule rule = { .kind = RULE_KINDS, .old = next_word(&line) };
            rule.new = next_word(&line);
            for (RuleKind i = RULE_FILE; i < RULE_KINDS; i += 1u)
            {
                rule.kind = slice_compare(kind, slice_of(rule_kinds[i])) == 0 ? i : rule.kind;
            }
            const size_t stars = count_stars(rule.old);
            const bool two = (rule.new.length != 0u) == (rule.kind != RULE_KEEP && rule.kind != RULE_EDIT);
            if (rule.kind == RULE_KINDS || rule.old.length == 0u || !two || next_word(&line).length != 0u || stars > (rule.kind == RULE_FILE ? 1u : 0u) || count_stars(rule.new) > stars)
            {
                die("%s:%zu: a rule is `file OLD NEW`, `dir OLD NEW`, `word OLD NEW`, `keep FILE` or `edit FILE`, and only a file's has a `*`, one on each side", name, number);
            }
            map.rules = grown(map.rules, &map.capacity, map.count + 1u, sizeof(Rule));
            map.rules[map.count] = rule;
            map.count += 1u;
        }
    }
    return map;
}

// Where the map puts a file, "?" if it can't say, or NULL where the file stays.
static char* map_place(const Map* map, Slice path)
{
    char* place = NULL;
    for (size_t i = 0u; i < map->count && place == NULL; i += 1u)
    {
        const Rule* rule = &map->rules[i];
        if (rule->kind == RULE_FILE)
        {
            const char* star = memchr(rule->old.bytes, '*', rule->old.length);
            const Slice before = slice_first(rule->old, star != NULL ? (size_t)(star - rule->old.bytes) : rule->old.length);
            const Slice after = slice_from(rule->old, before.length + (star != NULL ? 1u : 0u));
            const bool long_enough = path.length >= before.length + after.length;
            const Slice middle = long_enough ? slice_first(slice_from(path, before.length), path.length - before.length - after.length) : (Slice){ 0 };
            const bool one = star == NULL || after.length == 0u || middle.length == 0u || memchr(middle.bytes, '/', middle.length) == NULL;
            const bool fits = long_enough && one && slice_starts(path, before) && slice_ends(path, after) && (star != NULL || path.length == before.length);
            if (fits)
            {
                const char* into = memchr(rule->new.bytes, '*', rule->new.length);
                const Slice start = slice_first(rule->new, into != NULL ? (size_t)(into - rule->new.bytes) : rule->new.length);
                const Slice end = slice_from(rule->new, start.length + (into != NULL ? 1u : 0u));
                place = formatted("%.*s%.*s%.*s", (int)start.length, start.bytes, into != NULL ? (int)middle.length : 0, middle.bytes, (int)end.length, end.bytes);
            }
        }
    }
    return place;
}

// Whether the map has a `keep` or an `edit` for a file.
static bool map_names(const Map* map, RuleKind kind, Slice path)
{
    bool names = false;
    for (size_t i = 0u; i < map->count; i += 1u)
    {
        names = names || (map->rules[i].kind == kind && slice_compare(map->rules[i].old, path) == 0);
    }
    return names;
}

// ---------------------------------------------------------------------------
// The tracked files and their moves
// ---------------------------------------------------------------------------

typedef struct Pair Pair;
struct Pair
{
    Slice old;
    Slice new;
};

typedef struct Pairs Pairs;
struct Pairs
{
    Pair* items;
    size_t count;
    size_t capacity;
};

typedef struct Tree Tree;
struct Tree
{
    const char* root;
    Text list;
    Pairs files; // every tracked file with its new path, or the same one
    Pairs moves; // those that move
    Pairs names; // each file name that changes, with what stands for it in a text
};

// The mentions of old directories that stay. `merge` first learns those of the commit that the branch started from: main has them too, or has
// corrected them, and only what the branch brings is for its author.
typedef struct Left Left;
struct Left
{
    Pairs known; // a file and the line, and the mention
    Pairs homeless; // files without a place
    bool learns;
    size_t count;
};

static int pair_order(const void* a, const void* b)
{
    return slice_compare(((const Pair*)a)->old, ((const Pair*)b)->old);
}

static void pairs_add(Pairs* pairs, Slice old, Slice new)
{
    pairs->items = grown(pairs->items, &pairs->capacity, pairs->count + 1u, sizeof(Pair));
    pairs->items[pairs->count] = (Pair){ .old = old, .new = new };
    pairs->count += 1u;
}

static void pairs_sort(Pairs* pairs)
{
    if (pairs->count != 0u)
    {
        qsort(pairs->items, pairs->count, sizeof(Pair), pair_order);
    }
}

static const Pair* pairs_find(const Pairs* pairs, Slice old)
{
    const Pair key = { .old = old };
    return pairs->count != 0u ? bsearch(&key, pairs->items, pairs->count, sizeof(Pair), pair_order) : NULL;
}

static Slice file_name(Slice path)
{
    const char* slash = memrchr(path.bytes, '/', path.length);
    return slash != NULL ? slice_from(path, (size_t)(slash - path.bytes) + 1u) : path;
}

static Slice directory_of(Slice path)
{
    const char* slash = memrchr(path.bytes, '/', path.length);
    return slice_first(path, slash != NULL ? (size_t)(slash - path.bytes) : 0u);
}

// A sample is data: whatever it names can be its own.
static bool is_sample(Slice path)
{
    return slice_starts(path, slice_of("src/samples/"));
}

static bool is_source(Slice path)
{
    return slice_ends(path, slice_of(".c")) || slice_ends(path, slice_of(".h")) || slice_ends(path, slice_of(".cpp"));
}

// What stands for a file in a text that has named it without its directory: its path below src/buster/ or src/.
static Slice mention_of(Slice path)
{
    const Slice inner = slice_of("src/buster/");
    const Slice outer = slice_of("src/");
    return slice_starts(path, inner) ? slice_from(path, inner.length) : slice_starts(path, outer) ? slice_from(path, outer.length) : path;
}

static void tree_list(Tree* tree, const char* root)
{
    tree->root = root;
    if (git_status(root, &tree->list, "ls-files", "-z") != 0)
    {
        die("%s is no working tree of git", root);
    }
}

static bool tree_next(const Tree* tree, size_t* at, Slice* path)
{
    const bool has = *at < tree->list.length;
    if (has)
    {
        *path = slice_of(tree->list.bytes + *at);
        *at += path->length + 1u;
    }
    return has;
}

// Works out all moves, and ends the program when two files would have one place. A file that has none stays, with a message, unless the commit
// that the branch started from has it too: then main has decided about it.
static Tree tree_read(const char* root, const Map* map, Left* left)
{
    Tree tree = { 0 };
    tree_list(&tree, root);
    size_t at = 0u;
    for (Slice path; tree_next(&tree, &at, &path);)
    {
        char* place = map_place(map, path);
        if (place != NULL && strcmp(place, "?") == 0)
        {
            if (left->learns)
            {
                pairs_add(&left->homeless, path, path);
            }
            else if (pairs_find(&left->homeless, path) == NULL)
            {
                fprintf(stderr, "restructure: %s can't stay where it is, and the map has no place for it (docs/structure.md): move it by hand\n", path.bytes);
            }
            place = NULL;
        }
        const Slice new = place != NULL ? slice_of(place) : path;
        pairs_add(&tree.files, path, new);
        if (place != NULL)
        {
            pairs_add(&tree.moves, path, new);
            if (is_source(path) && !is_sample(new) && slice_compare(file_name(path), file_name(new)) != 0)
            {
                pairs_add(&tree.names, file_name(path), mention_of(new));
            }
        }
    }
    pairs_sort(&tree.files);
    pairs_sort(&tree.moves);
    pairs_sort(&tree.names);
    // A name that two files have stands for neither.
    size_t kept = 0u;
    for (size_t i = 0u; i < tree.names.count; i += 1u)
    {
        const bool twice = (i != 0u && pair_order(&tree.names.items[i - 1u], &tree.names.items[i]) == 0) || (i + 1u < tree.names.count && pair_order(&tree.names.items[i], &tree.names.items[i + 1u]) == 0);
        tree.names.items[kept] = tree.names.items[i];
        kept += twice ? 0u : 1u;
    }
    tree.names.count = kept;
    Pairs places = { 0 };
    for (size_t i = 0u; i < tree.files.count; i += 1u)
    {
        pairs_add(&places, tree.files.items[i].new, tree.files.items[i].old);
    }
    pairs_sort(&places);
    for (size_t i = 1u; i < places.count; i += 1u)
    {
        if (pair_order(&places.items[i - 1u], &places.items[i]) == 0)
        {
            die("%.*s and %.*s would both be %.*s", (int)places.items[i - 1u].new.length, places.items[i - 1u].new.bytes, (int)places.items[i].new.length, places.items[i].new.bytes,
                (int)places.items[i].old.length, places.items[i].old.bytes);
        }
    }
    return tree;
}

// ---------------------------------------------------------------------------
// The texts
// ---------------------------------------------------------------------------

typedef struct Line Line;
struct Line
{
    Slice text;
    size_t was; // its length before
    bool changed;
};

typedef struct Lines Lines;
struct Lines
{
    Line* items;
    size_t count;
    size_t capacity;
};

typedef struct Rewrite Rewrite;
struct Rewrite
{
    const Map* map;
    const Tree* tree;
    Pair file;     // the text's own
    bool brackets; // it has #includes with angle brackets below src/
    size_t line;
    Slice text; // the line's, as it was
    Left* left;
};

static bool is_word_byte(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

static bool is_path_byte(char c)
{
    return is_word_byte(c) || c == '.' || c == '-' || c == '+' || c == '/';
}

static bool is_commit(Slice text)
{
    size_t digits = 0u;
    while (digits < text.length && ((text.bytes[digits] >= '0' && text.bytes[digits] <= '9') || (text.bytes[digits] >= 'a' && text.bytes[digits] <= 'f')))
    {
        digits += 1u;
    }
    return digits == text.length && digits >= 7u;
}

// The start of the next part of a path behind `at`, or its length.
static size_t next_part(Slice path, size_t at)
{
    const char* slash = at < path.length ? memchr(path.bytes + at, '/', path.length - at) : NULL;
    return slash != NULL ? (size_t)(slash - path.bytes) + 1u : path.length;
}

// Whether a path is a commit's, or another repository's: then it stays.
static bool is_elsewhere(Slice path)
{
    static const char* const others[] = { "buster-performance", "buster-legacy", "llm-memory", "linux", "llvm-project" };
    bool elsewhere = false;
    for (size_t at = 0u; at < path.length; at = next_part(path, at))
    {
        const size_t next = next_part(path, at);
        const Slice part = slice_first(slice_from(path, at), next - at - (path.bytes[next - 1u] == '/' ? 1u : 0u));
        elsewhere = elsewhere || is_commit(part);
        for (size_t i = 0u; i < sizeof(others) / sizeof(others[0]); i += 1u)
        {
            elsewhere = elsewhere || slice_compare(part, slice_of(others[i])) == 0;
        }
    }
    return elsewhere;
}

// Writes `text` with each word of the map replaced. A word ends where no letter, digit or `_` follows, so a longer name that
// starts with it and a `-` changes too.
static void write_words(const Rewrite* rewrite, Slice text, Text* output)
{
    size_t done = 0u;
    for (size_t at = 0u; at < text.length;)
    {
        size_t length = 0u;
        if (at == 0u || !is_word_byte(text.bytes[at - 1u]))
        {
            for (size_t i = 0u; i < rewrite->map->count; i += 1u)
            {
                const Rule* rule = &rewrite->map->rules[i];
                const Slice rest = slice_from(text, at);
                if (rule->kind == RULE_WORD && length == 0u && slice_starts(rest, rule->old) && (rest.length == rule->old.length || !is_word_byte(rest.bytes[rule->old.length])))
                {
                    text_add(output, text.bytes + done, at - done);
                    text_add(output, rule->new.bytes, rule->new.length);
                    length = rule->old.length;
                    done = at + length;
                }
            }
        }
        at += length != 0u ? length : 1u;
    }
    text_add(output, text.bytes + done, text.length - done);
}

// The new form of a path of the repository that begins at the start of `path`, and how much of `path` it stands for. Of a
// directory that is only the part that has another name. Empty where there is none.
static Slice new_path(const Rewrite* rewrite, Slice path, size_t* length)
{
    const Slice root = slice_of("src/");
    // CMake's object of a file has its name with `.o` behind it.
    const Slice object = slice_of(".c.o");
    path.length -= slice_ends(path, object) ? 2u : 0u;
    const Pair* move = pairs_find(&rewrite->tree->moves, path);
    Slice new = move != NULL ? move->new : (Slice){ 0 };
    *length = path.length;
    // An #include names a file from src/ on.
    if (move == NULL && slice_starts(path, slice_of("buster/")))
    {
        move = pairs_find(&rewrite->tree->moves, slice_of(formatted("src/%.*s", (int)path.length, path.bytes)));
        new = move != NULL && slice_starts(move->new, root) ? slice_from(move->new, root.length) : new;
    }
    for (size_t i = 0u; new.length == 0u && i < rewrite->map->count; i += 1u)
    {
        const Rule* rule = &rewrite->map->rules[i];
        if (rule->kind == RULE_DIRECTORY && slice_starts(path, rule->old) && (path.length == rule->old.length || path.bytes[rule->old.length] == '/'))
        {
            new = rule->new;
            *length = rule->old.length;
        }
    }
    return new;
}

// Whether a path leads to a directory that files have left, or to a file that isn't there.
static bool is_left(const Rewrite* rewrite, Slice path)
{
    const Pairs* files = &rewrite->tree->files;
    bool left = false;
    if (pairs_find(files, path) == NULL)
    {
        while (path.length != 0u && path.bytes[path.length - 1u] == '/')
        {
            path.length -= 1u;
        }
        // The first two parts are enough to know it: a deeper one can be a name that the text makes up.
        const size_t first = next_part(path, 0u);
        const size_t second = next_part(path, first);
        const Slice start = slice_first(path, second);
        for (size_t i = 0u; !left && first < path.length && i < rewrite->tree->moves.count; i += 1u)
        {
            left = slice_starts(rewrite->tree->moves.items[i].old, start) && (start.bytes[start.length - 1u] == '/' || rewrite->tree->moves.items[i].old.bytes[start.length] == '/');
        }
    }
    return left;
}

static void write_left(const Rewrite* rewrite, Slice path)
{
    Left* const left = rewrite->left;
    const Slice place = slice_of(formatted("%.*s\n%.*s", (int)rewrite->file.new.length, rewrite->file.new.bytes, (int)rewrite->text.length, rewrite->text.bytes));
    if (left->learns)
    {
        pairs_add(&left->known, place, path);
    }
    else if (pairs_find(&left->known, place) == NULL)
    {
        printf("left: %.*s:%zu: %.*s\n", (int)rewrite->file.new.length, rewrite->file.new.bytes, rewrite->line, (int)path.length, path.bytes);
        left->count += 1u;
    }
}

// A sample that has old places or names and keeps them.
static void write_kept(const Rewrite* rewrite, Slice text)
{
    Left* const left = rewrite->left;
    const Slice place = slice_of(formatted("%.*s\n\n%.*s", (int)rewrite->file.new.length, rewrite->file.new.bytes, (int)text.length, text.bytes));
    if (left->learns)
    {
        pairs_add(&left->known, place, rewrite->file.new);
    }
    else if (pairs_find(&left->known, place) == NULL)
    {
        printf("kept: %.*s is a sample, so its old places and names stay. If they aren't what it tests, correct them by hand\n", (int)rewrite->file.new.length, rewrite->file.new.bytes);
        left->count += 1u;
    }
}

// Writes a run of a path's characters with what the map changes in it.
static void write_run(const Rewrite* rewrite, Slice run, Text* output)
{
    // A sentence's end isn't part of a path.
    Slice path = run;
    while (path.length != 0u && path.bytes[path.length - 1u] == '.')
    {
        path.length -= 1u;
    }
    const Slice end = slice_from(run, path.length);
    const bool slashes = path.length != 0u && memchr(path.bytes, '/', path.length) != NULL;
    size_t length = 0u;
    Slice new = { 0 };
    size_t at = 0u;
    if (slashes && !is_elsewhere(path))
    {
        while (at < path.length && new.length == 0u)
        {
            const Slice rest = slice_from(path, at);
            new = new_path(rewrite, rest, &length);
            if (new.length == 0u && is_left(rewrite, rest))
            {
                write_left(rewrite, path);
            }
            // From src/ on a path is the repository's, and no other one begins inside it.
            at = new.length != 0u ? at : slice_starts(rest, slice_of("src/")) ? path.length : next_part(path, at);
        }
    }
    else if (!slashes && !is_sample(rewrite->file.new))
    {
        const Pair* name = pairs_find(&rewrite->tree->names, path);
        new = name != NULL ? name->new : new;
        length = path.length;
    }
    if (new.length != 0u)
    {
        text_add(output, path.bytes, at);
        text_add(output, new.bytes, new.length);
        path = slice_from(path, at + length);
    }
    if (is_elsewhere(run))
    {
        text_add(output, path.bytes, path.length);
    }
    else
    {
        write_words(rewrite, path, output);
    }
    text_add(output, end.bytes, end.length);
}

// The way from a directory to a file, both from the root.
static char* relative_path(Slice directory, Slice file)
{
    size_t common = 0u;
    for (size_t at = 0u; at < directory.length;)
    {
        const size_t next = next_part(directory, at);
        const size_t length = next - (directory.bytes[next - 1u] == '/' ? 1u : 0u);
        const bool same = file.length > length && memcmp(directory.bytes, file.bytes, length) == 0 && file.bytes[length] == '/';
        common = same ? length + 1u : common;
        at = same ? next : directory.length;
    }
    Text path = { 0 };
    for (size_t at = common; at < directory.length; at = next_part(directory, at))
    {
        text_add(&path, "../", 3u);
    }
    text_add(&path, file.bytes + common, file.length - common);
    return path.bytes;
}

// The path from the root of a file that `path` names from `directory`.
static char* joined_path(Slice directory, Slice path)
{
    while (slice_starts(path, slice_of("../")) || slice_starts(path, slice_of("./")))
    {
        const bool up = path.bytes[1] == '.';
        directory = up ? directory_of(directory) : directory;
        path = slice_from(path, up ? 3u : 2u);
    }
    return formatted("%.*s%s%.*s", (int)directory.length, directory.bytes, directory.length != 0u ? "/" : "", (int)path.length, path.bytes);
}

// The file that a line includes with quotes, or an empty slice.
static Slice quoted_include(Slice line)
{
    Slice file = { 0 };
    Slice rest = slice_from(line, slice_spaces(line));
    if (rest.length != 0u && rest.bytes[0] == '#')
    {
        rest = slice_from(rest, 1u);
        rest = slice_from(rest, slice_spaces(rest));
        const Slice include = slice_of("include");
        if (slice_starts(rest, include))
        {
            rest = slice_from(rest, include.length);
            rest = slice_from(rest, slice_spaces(rest));
            const char* quote = rest.length > 1u && rest.bytes[0] == '"' ? memchr(rest.bytes + 1u, '"', rest.length - 1u) : NULL;
            file = quote != NULL ? (Slice){ rest.bytes + 1u, (size_t)(quote - rest.bytes) - 1u } : file;
        }
    }
    return file;
}

// Whether the letter at `at` isn't part of what follows it in a string: an escape's, as in \n, or a conversion's, as in %s and %.*s.
static bool ends_marker(Slice line, size_t at)
{
    const char letter = line.bytes[at];
    const Slice before = slice_first(line, at);
    const bool escape = at != 0u && line.bytes[at - 1u] == '\\' && (at == 1u || line.bytes[at - 2u] != '\\') && (letter == 'n' || letter == 't' || letter == 'r');
    return escape || (letter == 's' && (slice_ends(before, slice_of("%")) || slice_ends(before, slice_of("%.*"))));
}

static void write_line(const Rewrite* rewrite, Slice line, Text* output)
{
    const Slice include = is_source(rewrite->file.old) ? quoted_include(line) : (Slice){ 0 };
    const Pair* included = include.length != 0u ? pairs_find(&rewrite->tree->files, slice_of(joined_path(directory_of(rewrite->file.old), include))) : NULL;
    if (included != NULL)
    {
        const char* relative = relative_path(directory_of(rewrite->file.new), included->new);
        const bool bracket = rewrite->brackets && strncmp(relative, "../", 3u) == 0 && slice_starts(included->new, slice_of("src/"));
        const size_t before = (size_t)(include.bytes - line.bytes) - 1u;
        text_add(output, line.bytes, before);
        text_add(output, bracket ? "<" : "\"", 1u);
        text_add(output, bracket ? included->new.bytes + 4u : relative, bracket ? included->new.length - 4u : strlen(relative));
        text_add(output, bracket ? ">" : "\"", 1u);
        line = slice_from(line, before + include.length + 2u);
    }
    for (size_t at = 0u; at < line.length;)
    {
        size_t end = at;
        while (end < line.length && is_path_byte(line.bytes[end]) == is_path_byte(line.bytes[at]))
        {
            end += 1u;
        }
        const bool marker = ends_marker(line, at);
        end = marker ? at + 1u : end;
        const Slice piece = { line.bytes + at, end - at };
        if (is_path_byte(line.bytes[at]) && !marker)
        {
            write_run(rewrite, piece, output);
        }
        else
        {
            text_add(output, piece.bytes, piece.length);
        }
        at = end;
    }
}

// ---------------------------------------------------------------------------
// Wrapping
// ---------------------------------------------------------------------------

typedef enum Prose
{
    PROSE_NONE,
    PROSE_SLASHES, // comments behind `//`
    PROSE_HASHES,  // comments behind `#`
    PROSE_MARKDOWN,
} Prose;

static Prose prose_of(Slice path)
{
    static const char* const hashes[] = { ".yml", ".cmake", ".sh", ".txt", ".tests", ".flags", ".allow", ".clangd" };
    Prose prose = is_source(path) ? PROSE_SLASHES : slice_ends(path, slice_of(".md")) ? PROSE_MARKDOWN : PROSE_NONE;
    for (size_t i = 0u; prose == PROSE_NONE && i < sizeof(hashes) / sizeof(hashes[0]); i += 1u)
    {
        prose = slice_ends(path, slice_of(hashes[i])) ? PROSE_HASHES : prose;
    }
    return is_sample(path) ? PROSE_NONE : prose;
}

// Where a line of prose has its words: behind `start` characters, and the line that continues it has them behind `next`.
typedef struct Margin Margin;
struct Margin
{
    size_t start;
    size_t next;
    bool words;
    bool item; // it begins an item of a list
};

static size_t marker_length(Slice text)
{
    size_t digits = 0u;
    while (digits < text.length && text.bytes[digits] >= '0' && text.bytes[digits] <= '9')
    {
        digits += 1u;
    }
    const bool number = digits != 0u && digits + 1u < text.length && text.bytes[digits] == '.' && text.bytes[digits + 1u] == ' ';
    const bool bullet = text.length > 2u && (text.bytes[0] == '-' || text.bytes[0] == '*' || text.bytes[0] == '+') && text.bytes[1] == ' ';
    return number ? digits + 2u : bullet ? 2u : 0u;
}

// Whether a comment's line is a command, which is indented, or a row whose columns stand below each other. Such a line has nothing to do with the
// next one.
static bool is_row(Slice text, bool indented)
{
    static const char* const commands[] = { "cc ", "clang ", "gcc ", "git ", "./", "build/" };
    bool row = memmem(text.bytes, text.length, "  ", 2u) != NULL;
    for (size_t i = 0u; !row && indented && i < sizeof(commands) / sizeof(commands[0]); i += 1u)
    {
        row = slice_starts(text, slice_of(commands[i]));
    }
    return row;
}

static Margin margin_of(Prose prose, Slice line)
{
    Margin margin = { .start = slice_spaces(line) };
    Slice rest = slice_from(line, margin.start);
    const Slice leader = slice_of(prose == PROSE_SLASHES ? "// " : prose == PROSE_HASHES ? "# " : "");
    margin.words = prose != PROSE_NONE && slice_starts(rest, leader);
    if (margin.words)
    {
        rest = slice_from(rest, leader.length);
        margin.start += leader.length;
        const size_t spaces = slice_spaces(rest);
        rest = slice_from(rest, spaces);
        margin.start += spaces;
        const size_t marker = marker_length(rest);
        margin.item = marker != 0u;
        margin.next = margin.start + marker;
        // A table, a heading, a fence and a link's target are one line each.
        const bool one = prose == PROSE_MARKDOWN && rest.length != 0u && (rest.bytes[0] == '|' || rest.bytes[0] == '#' || rest.bytes[0] == '`' * (rest.length > 2u && rest.bytes[1] == '`' && rest.bytes[2] == '`') ||
                                                                          (rest.bytes[0] == '[' && memmem(rest.bytes, rest.length, "]: ", 3u) != NULL));
        margin.words = rest.length != 0u && !one && (prose == PROSE_MARKDOWN || !is_row(rest, spaces > 1u));
    }
    return margin;
}

// Where a line breaks so that at most `width` characters stay: the start of what goes on the next line, or 0. What moves
// there must not begin like an item of a list or a heading.
static size_t line_break(Slice line, size_t start, size_t width)
{
    size_t found = 0u;
    for (size_t at = start + 1u; at < line.length && at <= width; at += 1u)
    {
        const Slice rest = slice_from(line, at + 1u);
        if (line.bytes[at] == ' ' && rest.length != 0u && rest.bytes[0] != ' ' && line.bytes[at - 1u] != ' ' && marker_length(rest) == 0u && rest.bytes[0] != '#' && rest.bytes[0] != '|')
        {
            found = at + 1u;
        }
    }
    return found;
}

// Whether a line begins where it does on purpose: its first word would have fitted on the line before it, by the longest line
// of their paragraph.
static bool begins_itself(const Lines* lines, Prose prose, size_t at)
{
    size_t longest = 0u;
    for (size_t i = at; i != 0u && margin_of(prose, lines->items[i - 1u].text).words; i -= 1u)
    {
        longest = lines->items[i - 1u].was > longest ? lines->items[i - 1u].was : longest;
    }
    for (size_t i = at; i < lines->count && margin_of(prose, lines->items[i].text).words; i += 1u)
    {
        longest = lines->items[i].was > longest ? lines->items[i].was : longest;
    }
    const Slice words = slice_from(lines->items[at].text, margin_of(prose, lines->items[at].text).start);
    const char* space = memchr(words.bytes, ' ', words.length);
    const size_t first = space != NULL ? (size_t)(space - words.bytes) : words.length;
    return at != 0u && lines->items[at - 1u].was + 1u + first <= longest;
}

static void lines_add(Lines* lines, Line line)
{
    lines->items = grown(lines->items, &lines->capacity, lines->count + 1u, sizeof(Line));
    lines->items[lines->count] = line;
    lines->count += 1u;
}

// Wraps each changed line that has grown past its width: its last words go to the front of the line that continues it, or
// onto a new line if none does.
static Lines lines_wrapped(const Lines* lines, Prose prose)
{
    Lines wrapped = { 0 };
    Slice carried = { 0 };
    Margin before = { 0 }; // of the line that they come from
    Slice leader = { 0 };  // that line itself
    bool fence = false;
    for (size_t i = 0u; i < lines->count || carried.length != 0u;)
    {
        const bool has = i < lines->count;
        Line line = has ? lines->items[i] : (Line){ 0 };
        Margin margin = has && !fence ? margin_of(prose, line.text) : (Margin){ 0 };
        bool own = true; // it is one of `lines`
        if (carried.length != 0u)
        {
            const bool aligned = prose == PROSE_MARKDOWN || slice_spaces(line.text) == slice_spaces(leader);
            const bool continues = margin.words && !margin.item && margin.start == before.next && aligned && !begins_itself(lines, prose, i);
            // It begins as the line before does, with spaces in place of a list's marker.
            Text text = { 0 };
            text_add(&text, leader.bytes, before.start);
            for (size_t at = before.start; at < before.next; at += 1u)
            {
                text_add(&text, " ", 1u);
            }
            text_add(&text, carried.bytes, carried.length);
            if (continues)
            {
                text_add(&text, " ", 1u);
                text_add(&text, line.text.bytes + margin.start, line.text.length - margin.start);
            }
            line = (Line){ .text = { text.bytes, text.length }, .was = continues ? line.was : 0u, .changed = true };
            margin = (Margin){ .start = before.next, .next = before.next, .words = true };
            own = continues;
            carried = (Slice){ 0 };
        }
        i += own ? 1u : 0u;
        fence = fence != (own && prose == PROSE_MARKDOWN && slice_starts(slice_from(line.text, slice_spaces(line.text)), slice_of("```")));
        const size_t width = line.was > BUSTER_RESTRUCTURE_WIDTH ? line.was : BUSTER_RESTRUCTURE_WIDTH;
        const size_t split = line.changed && margin.words && line.text.length > width ? line_break(line.text, margin.next, width) : 0u;
        if (split != 0u)
        {
            carried = slice_from(line.text, split);
            before = margin;
            leader = line.text;
            line.text.length = split - 1u;
        }
        lines_add(&wrapped, line);
    }
    return wrapped;
}

// The whole text of a file by the map; false where it stays as it is.
static bool rewrite_text(Rewrite* rewrite, Slice text, Text* output)
{
    // At the start of a line: in a string it says nothing about this file.
    rewrite->brackets = slice_starts(text, slice_of("#include <buster/")) || memmem(text.bytes, text.length, "\n#include <buster/", 18u) != NULL;
    Lines lines = { 0 };
    bool changed = false;
    const bool last = text.length != 0u && text.bytes[text.length - 1u] == '\n';
    for (Slice line; slice_line(&text, &line);)
    {
        Text written = { 0 };
        rewrite->line = lines.count + 1u;
        rewrite->text = line;
        text_add(&written, "", 0u);
        write_line(rewrite, line, &written);
        const bool other = slice_compare(line, (Slice){ written.bytes, written.length }) != 0;
        lines_add(&lines, (Line){ .text = { written.bytes, written.length }, .was = line.length, .changed = other });
        changed = changed || other;
    }
    if (changed)
    {
        const Lines wrapped = lines_wrapped(&lines, prose_of(rewrite->file.new));
        for (size_t i = 0u; i < wrapped.count; i += 1u)
        {
            text_add(output, wrapped.items[i].text.bytes, wrapped.items[i].text.length);
            text_add(output, "\n", i + 1u < wrapped.count || last ? 1u : 0u);
        }
    }
    return changed;
}

// ---------------------------------------------------------------------------
// apply and check
// ---------------------------------------------------------------------------

static void pathspec_add(Text* paths, Slice path)
{
    text_add(paths, path.bytes, path.length);
    text_add(paths, "", 1u);
}

// Whether only directories stand above a path, as far as there is anything. A link to a directory isn't one: what is below it lies somewhere else,
// maybe in another checkout. What is there instead is named, with the file that it's about.
static bool parents_are_real(const char* root, Slice path, Slice file)
{
    bool real = true;
    bool more = true;
    char* const place = formatted("%s/%.*s", root, (int)path.length, path.bytes);
    for (char* slash = strchr(place + strlen(root) + 1u, '/'); real && more && slash != NULL; slash = strchr(slash + 1, '/'))
    {
        struct stat status;
        *slash = 0;
        more = lstat(place, &status) == 0;
        real = more ? S_ISDIR(status.st_mode) : errno == ENOENT;
        if (!real)
        {
            fprintf(stderr, "restructure: %s is in the way of %.*s: %s\n", place, (int)file.length, file.bytes, more ? "it's no directory" : strerror(errno));
        }
        *slash = '/';
    }
    return real;
}

// Whether nothing stands at a file's new place, and only directories above it. What is in the way is named.
static bool place_is_free(const char* root, Slice place, Slice file)
{
    bool is_free = parents_are_real(root, place, file);
    if (is_free)
    {
        const char* path = formatted("%s/%.*s", root, (int)place.length, place.bytes);
        struct stat status;
        const bool there = lstat(path, &status) == 0;
        is_free = !there && errno == ENOENT;
        if (!is_free)
        {
            fprintf(stderr, "restructure: %s is in the way of %.*s%s%s\n", path, (int)file.length, file.bytes, there ? "" : ": ", there ? "" : strerror(errno));
        }
    }
    return is_free;
}

// Ends the program, with everything as it was, if a file can't be read or moved. A rename would take the place of whatever stands there, and through a
// link it would take a file out of another checkout, or change it there.
static void check_places(const char* root, const Tree* tree)
{
    size_t wrong = 0u;
    for (size_t i = 0u; i < tree->files.count; i += 1u)
    {
        const Slice file = tree->files.items[i].old;
        const char* path = formatted("%s/%.*s", root, (int)file.length, file.bytes);
        struct stat status;
        bool there = parents_are_real(root, file, file);
        if (there)
        {
            there = lstat(path, &status) == 0 && (!S_ISREG(status.st_mode) || access(path, R_OK) == 0);
            if (!there)
            {
                fprintf(stderr, "restructure: %s is tracked and can't be read: %s\n", path, strerror(errno));
            }
        }
        wrong += there ? 0u : 1u;
    }
    for (size_t i = 0u; i < tree->moves.count; i += 1u)
    {
        wrong += place_is_free(root, tree->moves.items[i].new, tree->moves.items[i].old) ? 0u : 1u;
    }
    if (wrong != 0u)
    {
        die("%zu files are in the way or missing, so nothing was changed", wrong);
    }
}

// Moves the files of `root` and writes the new names into its texts. Returns the number of mentions that it left and named.
static size_t apply(const char* root, const Map* map, Left* left)
{
    const Tree tree = tree_read(root, map, left);
    check_places(root, &tree);
    // Where nothing moves any more, an old name in a text is there on purpose, or somebody has written it since.
    const size_t file_count = tree.moves.count != 0u ? tree.files.count : 0u;
    size_t texts = 0u;
    left->count = 0u;
    Text touched = { 0 };
    for (size_t i = 0u; i < file_count; i += 1u)
    {
        const Pair file = tree.files.items[i];
        const char* old_path = formatted("%s/%.*s", root, (int)file.old.length, file.old.bytes);
        const char* new_path = formatted("%s/%.*s", root, (int)file.new.length, file.new.bytes);
        const bool moves = slice_compare(file.old, file.new) != 0;
        struct stat status;
        if (lstat(old_path, &status) != 0)
        {
            die("%s is tracked and isn't there", old_path);
        }
        Text text = { 0 };
        Text output = { 0 };
        if (S_ISREG(status.st_mode) && !file_read(old_path, &text))
        {
            die("can't read %s", old_path);
        }
        // What has a zero byte is no text.
        const bool readable = S_ISREG(status.st_mode) && !map_names(map, RULE_KEEP, file.new) && memchr(text.bytes, 0, text.length) == NULL;
        Rewrite rewrite = { .map = map, .tree = &tree, .file = file, .left = left };
        const bool other = readable && rewrite_text(&rewrite, (Slice){ text.bytes, text.length }, &output);
        const bool changed = other && (!is_sample(file.new) || map_names(map, RULE_EDIT, file.new));
        if (other && !changed)
        {
            write_kept(&rewrite, (Slice){ text.bytes, text.length });
        }
        if (moves)
        {
            make_directories(new_path);
            if (rename(old_path, new_path) != 0)
            {
                die("can't move %s to %s", old_path, new_path);
            }
            // The directory goes with its last file.
            for (Slice directory = directory_of(file.old); directory.length != 0u; directory = directory_of(directory))
            {
                const bool empty = rmdir(formatted("%s/%.*s", root, (int)directory.length, directory.bytes)) == 0;
                directory.length = empty ? directory.length : 0u;
            }
            pathspec_add(&touched, file.old);
        }
        if (changed)
        {
            file_write(new_path, (Slice){ output.bytes, output.length }, status.st_mode & 07777u);
            texts += 1u;
        }
        if (moves || changed)
        {
            pathspec_add(&touched, file.new);
        }
    }
    if (touched.length != 0u)
    {
        // By force: they are tracked, whatever somebody's rules say about the new place.
        git_checked(root, (Slice){ touched.bytes, touched.length }, (char*[]){ "--literal-pathspecs", "add", "--all", "--force", "--pathspec-from-file=-", "--pathspec-file-nul", NULL });
    }
    if (left->learns)
    {
        pairs_sort(&left->known);
        pairs_sort(&left->homeless);
        printf("restructure: %zu files moved, %zu texts changed\n", tree.moves.count, texts);
    }
    else
    {
        printf("restructure: %zu files moved, %zu texts changed, %zu mentions left\n", tree.moves.count, texts, left->count);
    }
    return left->count;
}

static bool check(const char* root, const Map* map)
{
    Tree tree = { 0 };
    tree_list(&tree, root);
    size_t files = 0u;
    size_t wrong = 0u;
    size_t at = 0u;
    for (Slice path; tree_next(&tree, &at, &path);)
    {
        const char* place = map_place(map, path);
        const bool known = place != NULL && strcmp(place, "?") != 0;
        if (place != NULL)
        {
            printf("restructure: %s is in a place that files have left. %s%s\n", path.bytes, known ? "It belongs in " : "docs/structure.md, \"Layout and modules\", says where it belongs", known ? place : "");
        }
        wrong += place != NULL ? 1u : 0u;
        files += 1u;
    }
    printf("restructure: %zu files, %zu in a place that files have left\n", files, wrong);
    return wrong == 0u;
}

// ---------------------------------------------------------------------------
// A file of C, cut into its pieces
// ---------------------------------------------------------------------------

// What a piece gives the program, as far as its text says it.
typedef enum Gives
{
    GIVES_BODY,        // a function
    GIVES_PROTOTYPE,   // its declaration
    GIVES_TYPE,        // a structure, a union or an enumeration
    GIVES_NAME,        // the name of one alone
    GIVES_ALIAS,       // any other typedef
    GIVES_INITIALIZED, // an object with a value
    GIVES_TENTATIVE,   // one without
    GIVES_EXTERN,      // its declaration
    GIVES_MACRO,       // a #define or an #undef
    GIVES_ASSERTION,
    GIVES_OTHER,       // any other directive
    GIVES_UNKNOWN,
    GIVES_KINDS,
} Gives;

static const char* const gives_names[GIVES_KINDS] = { "body", "prototype", "type", "name", "typedef", "initialized", "tentative", "extern", "text", "assertion", "directive", "unknown" };

typedef struct CodeLine CodeLine;
struct CodeLine
{
    Slice text;
    const char* code; // the same characters, but for comments and what stands in quotes, which are spaces
    size_t number;    // in the file
};

// A branch of an #if. The first one of each #if has the lines of its #endif too.
typedef struct Branch Branch;
struct Branch
{
    size_t parent; // the branch around the #if, or BUSTER_RESTRUCTURE_NONE
    size_t region; // the first branch of the same #if
    size_t before; // the branch before this one, or BUSTER_RESTRUCTURE_NONE
    size_t order;
    size_t lead; // where the comments in front of the directive begin
    size_t first;
    size_t last;
    size_t end_lead;
    size_t end_first;
    size_t end_last;
    bool said; // a new file has it
    bool end_said;
};

typedef struct Piece Piece;
struct Piece
{
    size_t lead; // where what stands in front of it begins: blank lines and comments
    size_t first;
    size_t last;
    size_t branch; // the innermost one, or BUSTER_RESTRUCTURE_NONE
    Slice name;    // empty for a directive and an assertion
    Slice alias;   // of `typedef struct NAME {...} ALIAS;`
    Gives gives;
    bool is_inline;
};

// What the macros of a file stand for that its definitions begin with.
typedef struct Meanings Meanings;
struct Meanings
{
    Pairs statics;
    Pairs inlines;
};

typedef struct Code Code;
struct Code
{
    Slice path;
    const Meanings* meanings; // or NULL
    CodeLine* lines;
    size_t line_count;
    size_t line_capacity;
    Branch* branches;
    size_t branch_count;
    size_t branch_capacity;
    Piece* pieces;
    size_t piece_count;
    size_t piece_capacity;
    size_t top;  // the lines of the comment at the file's top
    size_t tail; // where what stands behind the last piece begins
    Text problems;
};

#define BUSTER_RESTRUCTURE_NONE SIZE_MAX
#define BUSTER_RESTRUCTURE_DEPTH 64u

static Slice trimmed(Slice text)
{
    text = slice_from(text, slice_spaces(text));
    while (text.length != 0u && (text.bytes[text.length - 1u] == ' ' || text.bytes[text.length - 1u] == '\t'))
    {
        text.length -= 1u;
    }
    return text;
}

static Slice code_of(const Code* code, size_t line)
{
    return trimmed((Slice){ .bytes = code->lines[line].code, .length = code->lines[line].text.length });
}

__attribute__((format(printf, 3, 4))) static void code_problem(Code* code, size_t line, const char* format, ...)
{
    char* message = NULL;
    va_list arguments;
    va_start(arguments, format);
    if (vasprintf(&message, format, arguments) < 0)
    {
        die("out of memory");
    }
    va_end(arguments);
    const char* const whole = formatted("%.*s:%zu: %s\n", (int)code->path.length, code->path.bytes, line < code->line_count ? code->lines[line].number : 0u, message);
    text_add(&code->problems, whole, strlen(whole));
}

static void code_lines(Code* code, Slice text)
{
    bool block = false;
    size_t number = 0u;
    for (Slice line; slice_line(&text, &line);)
    {
        char* const plain = slice_text(line);
        char quote = 0;
        size_t at = 0u;
        while (at < line.length)
        {
            const bool pair = at + 1u < line.length;
            const char c = line.bytes[at];
            size_t length = 1u;
            bool hidden = block || quote != 0;
            if (block)
            {
                block = !(pair && c == '*' && line.bytes[at + 1u] == '/');
                length = block ? 1u : 2u;
            }
            else if (quote != 0)
            {
                length = c == '\\' && pair ? 2u : 1u;
                hidden = c != quote;
                quote = c == quote ? 0 : quote;
            }
            else if (c == '/' && pair && (line.bytes[at + 1u] == '/' || line.bytes[at + 1u] == '*'))
            {
                hidden = true;
                block = line.bytes[at + 1u] == '*';
                length = block ? 2u : line.length - at;
            }
            else if (c == '"' || c == '\'')
            {
                quote = c;
            }
            if (hidden)
            {
                memset(plain + at, ' ', length);
            }
            at += length;
        }
        number += 1u;
        code->lines = grown(code->lines, &code->line_capacity, code->line_count + 1u, sizeof(CodeLine));
        code->lines[code->line_count] = (CodeLine){ .text = line, .code = plain, .number = number };
        code->line_count += 1u;
    }
}

typedef enum Directive
{
    DIRECTIVE_NONE,
    DIRECTIVE_IF,
    DIRECTIVE_IFDEF,
    DIRECTIVE_IFNDEF,
    DIRECTIVE_ELIF,
    DIRECTIVE_ELSE,
    DIRECTIVE_ENDIF,
    DIRECTIVE_DEFINE,
    DIRECTIVE_UNDEF,
    DIRECTIVE_OTHER,
} Directive;

static size_t word_length(Slice text)
{
    size_t length = 0u;
    while (length < text.length && is_word_byte(text.bytes[length]))
    {
        length += 1u;
    }
    return length;
}

// Which directive a line is, and what stands behind its word.
static Directive directive_of(Slice line, Slice* rest)
{
    static const char* const words[] = { "if", "ifdef", "ifndef", "elif", "else", "endif", "define", "undef" };
    Directive directive = DIRECTIVE_NONE;
    *rest = (Slice){ 0 };
    if (line.length != 0u && line.bytes[0] == '#')
    {
        line = slice_from(line, 1u);
        line = slice_from(line, slice_spaces(line));
        const Slice word = slice_first(line, word_length(line));
        directive = DIRECTIVE_OTHER;
        for (size_t i = 0u; i < sizeof(words) / sizeof(words[0]); i += 1u)
        {
            directive = slice_compare(word, slice_of(words[i])) == 0 ? (Directive)(DIRECTIVE_IF + i) : directive;
        }
        *rest = trimmed(slice_from(line, word.length));
    }
    return directive;
}

// The last line of the directive that begins at a line.
static size_t directive_end(const Code* code, size_t line)
{
    while (line + 1u < code->line_count && slice_ends(trimmed(code->lines[line].text), slice_of("\\")))
    {
        line += 1u;
    }
    return line;
}

// ---------------------------------------------------------------------------
// Conditions that the move decides
// ---------------------------------------------------------------------------

// A macro that a new file no longer asks for, or a constant that one is compared with.
typedef struct Value Value;
struct Value
{
    Slice name;
    long number;
    bool is_defined;
    bool is_asked; // an #if about it goes. The values behind it, up to the next one of these, are its constants
};

typedef struct Values Values;
struct Values
{
    Value* items;
    size_t count;
    size_t capacity;
};

typedef struct Truth Truth;
struct Truth
{
    long number;
    bool known;
};

static const Value* value_of(const Values* values, Slice name)
{
    const Value* found = NULL;
    for (size_t i = 0u; i < values->count; i += 1u)
    {
        found = slice_compare(values->items[i].name, name) == 0 ? &values->items[i] : found;
    }
    return found;
}

static bool take(Slice* text, const char* mark)
{
    *text = slice_from(*text, slice_spaces(*text));
    const bool has = slice_starts(*text, slice_of(mark));
    *text = has ? slice_from(*text, strlen(mark)) : *text;
    return has;
}

static Truth truth_either(const Values* values, Slice* text);

// `defined`, a name, a number, a parenthesis or `!`. What it can't read isn't known.
static Truth truth_one(const Values* values, Slice* text)
{
    Truth truth = { 0 };
    if (take(text, "!"))
    {
        truth = truth_one(values, text);
        truth.number = truth.number == 0;
    }
    else if (take(text, "("))
    {
        truth = truth_either(values, text);
        truth.known = take(text, ")") && truth.known;
    }
    else
    {
        *text = slice_from(*text, slice_spaces(*text));
        Slice word = slice_first(*text, word_length(*text));
        *text = slice_from(*text, word.length);
        const bool asks = slice_compare(word, slice_of("defined")) == 0;
        if (asks)
        {
            const bool open = take(text, "(");
            *text = slice_from(*text, slice_spaces(*text));
            word = slice_first(*text, word_length(*text));
            *text = slice_from(*text, word.length);
            truth.known = !open || take(text, ")");
        }
        const Value* const value = value_of(values, word);
        char* end = NULL;
        char* const digits = slice_text(word);
        const long number = strtol(digits, &end, 0);
        const bool is_number = word.length != 0u && word.bytes[0] >= '0' && word.bytes[0] <= '9';
        if (asks)
        {
            truth = (Truth){ .number = value != NULL && value->is_defined, .known = truth.known && value != NULL };
        }
        else if (is_number)
        {
            truth = (Truth){ .number = number, .known = true };
        }
        else
        {
            truth = (Truth){ .number = value != NULL && value->is_defined ? value->number : 0, .known = value != NULL };
        }
    }
    return truth;
}

static Truth truth_same(const Values* values, Slice* text)
{
    Truth truth = truth_one(values, text);
    bool equal = take(text, "==");
    if (equal || take(text, "!="))
    {
        const Truth other = truth_one(values, text);
        truth = (Truth){ .number = (truth.number == other.number) == equal, .known = truth.known && other.known };
    }
    return truth;
}

static Truth truth_both(const Values* values, Slice* text)
{
    Truth truth = truth_same(values, text);
    while (take(text, "&&"))
    {
        const Truth other = truth_same(values, text);
        const bool no = (truth.known && truth.number == 0) || (other.known && other.number == 0);
        truth = (Truth){ .number = !no, .known = no || (truth.known && other.known) };
    }
    return truth;
}

static Truth truth_either(const Values* values, Slice* text)
{
    Truth truth = truth_both(values, text);
    while (take(text, "||"))
    {
        const Truth other = truth_both(values, text);
        const bool yes = (truth.known && truth.number != 0) || (other.known && other.number != 0);
        truth = (Truth){ .number = yes, .known = yes || (truth.known && other.known) };
    }
    return truth;
}

static Truth truth_of(const Values* values, Directive directive, Slice condition)
{
    Truth truth = { 0 };
    if (directive == DIRECTIVE_IFDEF || directive == DIRECTIVE_IFNDEF)
    {
        const Value* const value = value_of(values, condition);
        truth = (Truth){ .number = (value != NULL && value->is_defined) == (directive == DIRECTIVE_IFDEF), .known = value != NULL };
    }
    else
    {
        truth = truth_either(values, &condition);
        condition = trimmed(condition);
        truth.known = truth.known && condition.length == 0u;
    }
    return truth;
}

// Whether a text has a word, by itself.
static bool has_word(Slice text, Slice word)
{
    bool has = false;
    for (size_t at = 0u; !has && at + word.length <= text.length; at += 1u)
    {
        const bool begins = at == 0u || !is_word_byte(text.bytes[at - 1u]);
        has = word.length != 0u && begins && slice_starts(slice_from(text, at), word) && (at + word.length == text.length || !is_word_byte(text.bytes[at + word.length]));
    }
    return has;
}

// Whether a condition asks for one of the macros that the values are about.
static bool values_asked(const Values* values, Slice condition)
{
    bool asked = false;
    for (size_t i = 0u; !asked && i < values->count; i += 1u)
    {
        asked = values->items[i].is_asked && has_word(condition, values->items[i].name);
    }
    return asked;
}

// Takes out the lines of each #if that asks for one of the macros and that the values decide, with what stands in its other branches.
// `dropped` gets them, a line each.
static void code_decide(Code* code, const Values* values, Pairs* dropped)
{
    struct
    {
        bool decided;
        bool live;
        bool taken;
    } levels[BUSTER_RESTRUCTURE_DEPTH];
    size_t depth = 0u;
    size_t dead = 0u; // how many levels are not live
    size_t kept = 0u;
    for (size_t i = 0u; values->count != 0u && i < code->line_count;)
    {
        Slice condition;
        const size_t last = directive_end(code, i);
        const Directive directive = directive_of(code_of(code, i), &condition);
        const bool asks = values_asked(values, condition);
        const Truth truth = truth_of(values, directive, condition);
        bool drop = dead != 0u;
        if (directive == DIRECTIVE_IF || directive == DIRECTIVE_IFDEF || directive == DIRECTIVE_IFNDEF)
        {
            if (depth == BUSTER_RESTRUCTURE_DEPTH)
            {
                die("%.*s:%zu: too many conditions inside each other", (int)code->path.length, code->path.bytes, code->lines[i].number);
            }
            const bool decided = !drop && asks && truth.known;
            const bool live = !decided || truth.number != 0;
            levels[depth].decided = decided;
            levels[depth].live = live;
            levels[depth].taken = live;
            depth += 1u;
            dead += live ? 0u : 1u;
            drop = drop || decided;
        }
        else if ((directive == DIRECTIVE_ELIF || directive == DIRECTIVE_ELSE) && depth != 0u && levels[depth - 1u].decided)
        {
            const bool was = levels[depth - 1u].live;
            const bool live = !levels[depth - 1u].taken && (directive == DIRECTIVE_ELSE || truth.number != 0);
            if (directive == DIRECTIVE_ELIF && !levels[depth - 1u].taken && !truth.known)
            {
                code_problem(code, i, "this #elif can't be decided, though the #if above it was");
            }
            levels[depth - 1u].live = live;
            levels[depth - 1u].taken = levels[depth - 1u].taken || live;
            dead = dead + (was ? 1u : 0u) - (live ? 1u : 0u);
            drop = true;
        }
        else if (directive == DIRECTIVE_ENDIF && depth != 0u)
        {
            depth -= 1u;
            drop = drop || levels[depth].decided;
            dead -= levels[depth].live ? 0u : 1u;
        }
        const size_t end = directive == DIRECTIVE_NONE ? i : last;
        for (; i <= end; i += 1u)
        {
            if (!drop)
            {
                code->lines[kept] = code->lines[i];
                kept += 1u;
            }
            else if (trimmed(code->lines[i].text).length != 0u)
            {
                pairs_add(dropped, slice_of(formatted("%.*s\n%s", (int)code->path.length, code->path.bytes, slice_text(trimmed(code->lines[i].text)))), slice_of(formatted("%zu", code->lines[i].number)));
            }
        }
    }
    code->line_count = values->count != 0u ? kept : code->line_count;
}

// ---------------------------------------------------------------------------
// The cut
// ---------------------------------------------------------------------------

typedef struct Token Token;
struct Token
{
    Slice text;
    bool word; // a name or a keyword
};

typedef struct Tokens Tokens;
struct Tokens
{
    Token* items;
    size_t count;
    size_t capacity;
};

// The tokens of some lines. Of an #if inside them only the first branch counts, so that the brackets of a definition match.
static Tokens tokens_of(const Code* code, size_t first, size_t last)
{
    Tokens tokens = { 0 };
    bool others[BUSTER_RESTRUCTURE_DEPTH] = { false };
    size_t depth = 0u;
    size_t hidden = 0u;
    for (size_t i = first; i <= last;)
    {
        Slice rest;
        Slice line = code_of(code, i);
        const Directive directive = directive_of(line, &rest);
        if (directive == DIRECTIVE_NONE)
        {
            while (hidden == 0u && line.length != 0u)
            {
                const size_t length = word_length(line);
                tokens.items = grown(tokens.items, &tokens.capacity, tokens.count + 1u, sizeof(Token));
                tokens.items[tokens.count] = (Token){ .text = slice_first(line, length != 0u ? length : 1u), .word = length != 0u && (line.bytes[0] < '0' || line.bytes[0] > '9') };
                tokens.count += 1u;
                line = slice_from(line, length != 0u ? length : 1u);
                line = slice_from(line, slice_spaces(line));
            }
            i += 1u;
        }
        else
        {
            if (directive <= DIRECTIVE_IFNDEF && depth < BUSTER_RESTRUCTURE_DEPTH)
            {
                others[depth] = false;
                depth += 1u;
            }
            else if (depth != 0u && (directive == DIRECTIVE_ELIF || directive == DIRECTIVE_ELSE))
            {
                hidden += others[depth - 1u] ? 0u : 1u;
                others[depth - 1u] = true;
            }
            else if (depth != 0u && directive == DIRECTIVE_ENDIF)
            {
                depth -= 1u;
                hidden -= others[depth] ? 1u : 0u;
            }
            i = directive_end(code, i) + 1u;
        }
    }
    return tokens;
}

static bool token_is(const Tokens* tokens, size_t at, const char* text)
{
    return at < tokens->count && slice_compare(tokens->items[at].text, slice_of(text)) == 0;
}

static bool token_in(const Tokens* tokens, size_t at, const char* const* words, size_t count)
{
    bool in = false;
    for (size_t i = 0u; i < count; i += 1u)
    {
        in = in || token_is(tokens, at, words[i]);
    }
    return in;
}

// The token that closes the bracket at a token, or the count of them.
static size_t token_match(const Tokens* tokens, size_t at)
{
    size_t depth = 0u;
    bool closed = false;
    for (; !closed && at < tokens->count; at += closed ? 0u : 1u)
    {
        const char c = tokens->items[at].text.bytes[0];
        depth += c == '(' || c == '[' || c == '{' ? 1u : 0u;
        depth -= (c == ')' || c == ']' || c == '}') && depth != 0u ? 1u : 0u;
        closed = depth == 0u;
    }
    return at;
}

// A macro in capitals, as the project's attributes are.
static bool is_capitals(Slice word)
{
    bool line = false;
    bool capitals = word.length != 0u;
    for (size_t i = 0u; i < word.length; i += 1u)
    {
        line = line || word.bytes[i] == '_';
        capitals = capitals && (word.bytes[i] < 'a' || word.bytes[i] > 'z');
    }
    return capitals && line;
}

// Finds the name that a declaration without its storage words declares, from a token on.
static void piece_declares(Piece* piece, const Tokens* tokens, size_t at, bool is_typedef, bool is_extern)
{
    Gives gives = GIVES_KINDS;
    while (gives == GIVES_KINDS)
    {
        const bool named = at != 0u && at <= tokens->count && tokens->items[at - 1u].word;
        if (at >= tokens->count || token_is(tokens, at, "{") || token_is(tokens, at, ",") || token_is(tokens, at, ":"))
        {
            gives = GIVES_UNKNOWN;
        }
        else if (token_is(tokens, at, "(") && token_is(tokens, at + 1u, "*"))
        {
            // A pointer to a function: its name stands behind the star.
            size_t inner = at + 1u;
            while (token_is(tokens, inner, "*") || token_is(tokens, inner, "const") || token_is(tokens, inner, "volatile"))
            {
                inner += 1u;
            }
            piece->name = inner < tokens->count && tokens->items[inner].word ? tokens->items[inner].text : piece->name;
            at = token_match(tokens, at) + 1u;
            at = token_is(tokens, at, "(") ? token_match(tokens, at) + 1u : at;
        }
        else if (token_is(tokens, at, "("))
        {
            const size_t behind = token_match(tokens, at) + 1u;
            const bool body = token_is(tokens, behind, "{");
            if (named && (body || token_is(tokens, behind, ";")))
            {
                piece->name = tokens->items[at - 1u].text;
                gives = is_typedef ? GIVES_ALIAS : body ? GIVES_BODY : GIVES_PROTOTYPE;
                at = body ? token_match(tokens, behind) : behind;
            }
            else
            {
                at = behind; // a macro with arguments, or typeof
            }
        }
        else if (token_is(tokens, at, "["))
        {
            piece->name = named && piece->name.length == 0u ? tokens->items[at - 1u].text : piece->name;
            at = token_match(tokens, at) + 1u;
        }
        else if (token_is(tokens, at, "=") || token_is(tokens, at, ";"))
        {
            const bool valued = token_is(tokens, at, "=");
            piece->name = named && piece->name.length == 0u ? tokens->items[at - 1u].text : piece->name;
            gives = is_typedef ? GIVES_ALIAS : valued ? GIVES_INITIALIZED : is_extern ? GIVES_EXTERN : GIVES_TENTATIVE;
            while (valued && at < tokens->count && !token_is(tokens, at, ";"))
            {
                const char c = tokens->items[at].text.bytes[0];
                at = c == '(' || c == '[' || c == '{' ? token_match(tokens, at) + 1u : at + 1u;
            }
        }
        else
        {
            at += 1u;
        }
    }
    // Nothing may stand behind it: a second definition on its lines would go along unseen.
    piece->gives = piece->name.length != 0u && at + 1u == tokens->count ? gives : GIVES_UNKNOWN;
}

// Says what a definition or a declaration gives, and under which name.
static void piece_read(const Code* code, Piece* piece)
{
    static const char* const dropped[] = { "__attribute__", "_Alignas", "alignas", "__asm__", "__extension__" };
    static const char* const storage[] = { "typedef", "extern", "static", "inline", "__inline__", "_Thread_local", "__thread", "_Noreturn", "const", "volatile", "register" };
    static const char* const records[] = { "struct", "union", "enum" };
    Tokens tokens = tokens_of(code, piece->first, piece->last);
    size_t kept = 0u;
    for (size_t i = 0u; i < tokens.count; i += 1u)
    {
        if (token_in(&tokens, i, dropped, sizeof(dropped) / sizeof(dropped[0])))
        {
            i = token_is(&tokens, i + 1u, "(") ? token_match(&tokens, i + 1u) : i;
        }
        else
        {
            tokens.items[kept] = tokens.items[i];
            kept += 1u;
        }
    }
    tokens.count = kept;
    size_t at = 0u;
    bool is_typedef = false;
    bool is_extern = false;
    for (bool more = true; more;)
    {
        more = token_in(&tokens, at, storage, sizeof(storage) / sizeof(storage[0]));
        is_typedef = is_typedef || token_is(&tokens, at, "typedef");
        is_extern = is_extern || token_is(&tokens, at, "extern");
        const bool meant = code->meanings != NULL && at < tokens.count && pairs_find(&code->meanings->inlines, tokens.items[at].text) != NULL;
        piece->is_inline = piece->is_inline || meant || token_is(&tokens, at, "inline") || token_is(&tokens, at, "__inline__");
        // An attribute's macro, alone or with arguments, stands in front of another word.
        const size_t behind = token_is(&tokens, at + 1u, "(") ? token_match(&tokens, at + 1u) + 1u : at + 1u;
        const bool macro = at < tokens.count && is_capitals(tokens.items[at].text) && behind < tokens.count && tokens.items[behind].word;
        at = macro ? behind : at + (more ? 1u : 0u);
        more = more || macro;
    }
    const bool record = token_in(&tokens, at, records, sizeof(records) / sizeof(records[0]));
    const bool tagged = record && at + 1u < tokens.count && tokens.items[at + 1u].word;
    size_t open = at + (tagged ? 2u : 1u);
    // An enumeration can say which type it has.
    while (record && token_is(&tokens, open, ":") && open + 1u < tokens.count && tokens.items[open + 1u].word)
    {
        open += 2u;
    }
    const size_t behind = record && token_is(&tokens, open, "{") ? token_match(&tokens, open) + 1u : 0u;
    if (token_is(&tokens, at, "_Static_assert") || token_is(&tokens, at, "static_assert"))
    {
        piece->gives = GIVES_ASSERTION;
    }
    else if (behind != 0u && (is_typedef || token_is(&tokens, behind, ";")))
    {
        // An enumeration without a name goes by its first constant.
        const bool nameless = !tagged && !is_typedef && token_is(&tokens, at, "enum") && open + 1u < tokens.count;
        piece->alias = is_typedef && behind < tokens.count && tokens.items[behind].word ? tokens.items[behind].text : piece->alias;
        piece->name = tagged ? tokens.items[at + 1u].text : nameless ? tokens.items[open + 1u].text : piece->alias;
        piece->gives = piece->name.length != 0u && tokens.count == behind + (is_typedef ? 2u : 1u) ? GIVES_TYPE : GIVES_UNKNOWN;
    }
    else if (record && tagged && !is_typedef && token_is(&tokens, open, ";"))
    {
        piece->name = tokens.items[at + 1u].text;
        piece->gives = GIVES_NAME;
    }
    else if (record && tagged && is_typedef && open + 2u == tokens.count && slice_compare(tokens.items[at + 1u].text, tokens.items[open].text) == 0)
    {
        piece->name = tokens.items[open].text;
        piece->alias = piece->name;
        piece->gives = GIVES_NAME;
    }
    else
    {
        piece_declares(piece, &tokens, behind != 0u ? behind : at, is_typedef, is_extern);
    }
}

static void piece_add(Code* code, Piece piece)
{
    code->pieces = grown(code->pieces, &code->piece_capacity, code->piece_count + 1u, sizeof(Piece));
    code->pieces[code->piece_count] = piece;
    code->piece_count += 1u;
}

// The last line of the definition that begins at a line, or BUSTER_RESTRUCTURE_NONE if the condition around it ends in its middle.
static size_t definition_end(Code* code, size_t line)
{
    size_t depths[BUSTER_RESTRUCTURE_DEPTH];
    size_t inner = 0u;
    size_t depth = 0u;
    size_t end = BUSTER_RESTRUCTURE_NONE;
    bool crossed = false;
    size_t at = line;
    for (; !crossed && end == BUSTER_RESTRUCTURE_NONE && at < code->line_count;)
    {
        Slice rest;
        const Slice text = code_of(code, at);
        const Directive directive = directive_of(text, &rest);
        size_t next = at + 1u;
        if (directive != DIRECTIVE_NONE)
        {
            next = directive_end(code, at) + 1u;
            crossed = inner == 0u && directive >= DIRECTIVE_ELIF && directive <= DIRECTIVE_ENDIF;
            if (directive <= DIRECTIVE_IFNDEF && inner < BUSTER_RESTRUCTURE_DEPTH)
            {
                depths[inner] = depth;
                inner += 1u;
            }
            else if (!crossed && (directive == DIRECTIVE_ELIF || directive == DIRECTIVE_ELSE))
            {
                depth = depths[inner - 1u];
            }
            else if (!crossed && directive == DIRECTIVE_ENDIF)
            {
                inner -= 1u;
            }
        }
        for (size_t i = 0u; directive == DIRECTIVE_NONE && i < text.length; i += 1u)
        {
            const char c = text.bytes[i];
            depth += c == '(' || c == '[' || c == '{' ? 1u : 0u;
            depth -= (c == ')' || c == ']' || c == '}') && depth != 0u ? 1u : 0u;
        }
        const bool closes = directive == DIRECTIVE_NONE && (slice_ends(text, slice_of(";")) || slice_ends(text, slice_of("}")));
        end = closes && depth == 0u && inner == 0u ? at : end;
        at = next;
    }
    if (!crossed && end == BUSTER_RESTRUCTURE_NONE)
    {
        code_problem(code, line, "this definition has no end");
        end = code->line_count - 1u;
    }
    return end;
}

// Cuts the lines into pieces, each with its place among the conditions.
static void code_cut(Code* code)
{
    size_t branch = BUSTER_RESTRUCTURE_NONE;
    while (code->top < code->line_count && code_of(code, code->top).length == 0u && trimmed(code->lines[code->top].text).length != 0u)
    {
        code->top += 1u;
    }
    size_t lead = code->top;
    size_t started = BUSTER_RESTRUCTURE_NONE; // the condition that a definition begins with, once it was tried
    for (size_t i = lead; i < code->line_count;)
    {
        Slice rest;
        const Slice line = code_of(code, i);
        const Directive directive = directive_of(line, &rest);
        const size_t last = directive_end(code, i);
        if (line.length == 0u)
        {
            i += 1u;
        }
        else if (directive >= DIRECTIVE_IF && directive <= DIRECTIVE_ELSE && i != started)
        {
            const bool first = directive <= DIRECTIVE_IFNDEF;
            if (!first && branch == BUSTER_RESTRUCTURE_NONE)
            {
                code_problem(code, i, "a branch without an #if");
            }
            else
            {
                const Branch* const around = branch != BUSTER_RESTRUCTURE_NONE ? &code->branches[branch] : NULL;
                Branch new = { .lead = lead, .first = i, .last = last, .before = BUSTER_RESTRUCTURE_NONE, .region = code->branch_count, .parent = branch };
                if (!first)
                {
                    new.parent = around->parent;
                    new.region = around->region;
                    new.order = around->order + 1u;
                    new.before = branch;
                }
                code->branches = grown(code->branches, &code->branch_capacity, code->branch_count + 1u, sizeof(Branch));
                code->branches[code->branch_count] = new;
                branch = code->branch_count;
                code->branch_count += 1u;
            }
            i = last + 1u;
            lead = i;
        }
        else if (directive == DIRECTIVE_ENDIF)
        {
            if (branch == BUSTER_RESTRUCTURE_NONE)
            {
                code_problem(code, i, "an #endif without an #if");
            }
            else
            {
                Branch* const region = &code->branches[code->branches[branch].region];
                region->end_lead = lead;
                region->end_first = i;
                region->end_last = last;
                branch = region->parent;
            }
            i = last + 1u;
            lead = i;
        }
        else if (directive != DIRECTIVE_NONE && i != started)
        {
            const bool macro = directive == DIRECTIVE_DEFINE || directive == DIRECTIVE_UNDEF;
            piece_add(code, (Piece){ .lead = lead, .first = i, .last = last, .branch = branch, .gives = macro ? GIVES_MACRO : GIVES_OTHER, .name = slice_first(rest, macro ? word_length(rest) : 0u) });
            i = last + 1u;
            lead = i;
        }
        else
        {
            const size_t end = definition_end(code, i);
            const Branch* const around = branch != BUSTER_RESTRUCTURE_NONE ? &code->branches[branch] : NULL;
            const bool alone = around != NULL && around->order == 0u && branch + 1u == code->branch_count && (code->piece_count == 0u || code->pieces[code->piece_count - 1u].last < around->first);
            if (end != BUSTER_RESTRUCTURE_NONE)
            {
                Piece piece = { .lead = lead, .first = i, .last = end, .branch = branch, .gives = GIVES_UNKNOWN };
                piece_read(code, &piece);
                piece_add(code, piece);
                i = end + 1u;
                lead = i;
            }
            else if (alone && i != started)
            {
                // The condition is about the definition's first lines alone, so it's a part of it.
                started = around->first;
                lead = around->lead;
                i = around->first;
                branch = around->parent;
                code->branch_count -= 1u;
            }
            else
            {
                code_problem(code, i, "a condition ends in the middle of this definition");
                i = code->line_count;
            }
        }
    }
    if (branch != BUSTER_RESTRUCTURE_NONE)
    {
        code_problem(code, code->branches[branch].first, "this #if has no #endif");
    }
    code->tail = lead;
}

// A file as its pieces, with the conditions that `values` decide taken out.
static Code code_read(Slice path, Slice text, const Values* values, const Meanings* meanings, Pairs* dropped)
{
    Code code = { .path = path, .meanings = meanings };
    code_lines(&code, text);
    code_decide(&code, values, dropped);
    code_cut(&code);
    return code;
}

// ---------------------------------------------------------------------------
// The list of names
// ---------------------------------------------------------------------------

typedef enum NameKind
{
    NAME_TO,
    NAME_IN,
    NAME_STATE,
    NAME_GONE,
    NAME_HAND,
    NAME_UNSEEN,
    NAME_OUTSIDE,
    NAME_WITHOUT,
    NAME_KINDS,
} NameKind;

static const char* const name_kinds[NAME_KINDS] = { "to", "in", "state", "gone", "hand", "unseen", "outside", "without" };

typedef struct NameRule NameRule;
struct NameRule
{
    NameKind kind;
    Slice pattern;
    Slice file; // or the reason, or what a program no longer has
};

// What the list says of one old file.
typedef struct Section Section;
struct Section
{
    Slice file;
    NameRule* rules;
    size_t rule_count;
    size_t rule_capacity;
    Values values;
    Meanings meanings;
    Pairs sizes;    // a table's name and how many elements its declaration says
    Pairs declares; // words that a declaration made from a definition has otherwise
    Pairs includes; // what stands for an #include of the file
};

// How a new file begins.
typedef struct Top Top;
struct Top
{
    Slice file;
    Text text;
};

typedef struct Names Names;
struct Names
{
    bool staged;
    Section* sections;
    size_t section_count;
    size_t section_capacity;
    Top* tops;
    size_t top_count;
    size_t top_capacity;
    Pairs programs; // whose units are others after the move
    Pairs places;   // of the command line: a name and its file
};

// Whether a name fits a pattern, in which each * stands for any characters.
static bool fits(Slice pattern, Slice name)
{
    const char* const star = memchr(pattern.bytes, '*', pattern.length);
    const size_t before = star != NULL ? (size_t)(star - pattern.bytes) : pattern.length;
    bool fit = slice_starts(name, slice_first(pattern, before)) && (star != NULL || name.length == before);
    if (fit && star != NULL)
    {
        const Slice rest = slice_from(pattern, before + 1u);
        fit = rest.length == 0u;
        for (size_t at = before; !fit && at <= name.length; at += 1u)
        {
            fit = fits(rest, slice_from(name, at));
        }
    }
    return fit;
}

static const Top* top_of(const Names* names, Slice file)
{
    const Top* top = NULL;
    for (size_t i = 0u; i < names->top_count; i += 1u)
    {
        top = slice_compare(names->tops[i].file, file) == 0 ? &names->tops[i] : top;
    }
    return top;
}

static const Section* section_of(const Names* names, Slice file)
{
    const Section* section = NULL;
    for (size_t i = 0u; i < names->section_count; i += 1u)
    {
        section = slice_compare(names->sections[i].file, file) == 0 ? &names->sections[i] : section;
    }
    return section;
}

static Names names_read(Slice text, const char* path)
{
    static const char wrong[] = "a line is `staged`, `units PROGRAM...`, `file FILE`, `decide MACRO=NUMBER [NAME=NUMBER...]`, `means MACRO static|inline`, `size NAME=NUMBER...`, `to FILE PATTERN...`, `in FILE PATTERN...`, `state FILE PATTERN...`, `gone PATTERN...`, `hand PATTERN REASON`, "
                                "`unseen PATTERN REASON`, `outside PATTERN REASON`, `without PROGRAM NAME...`, `declare WORD [WORD]`, `include FILE...`, `new FILE` or `| TEXT` behind it";
    Names names = { 0 };
    size_t number = 0u;
    bool top = false;
    for (Slice line; slice_line(&text, &line);)
    {
        number += 1u;
        const Slice whole = line;
        const Slice word = next_word(&line);
        Section* const section = names.section_count != 0u && !top ? &names.sections[names.section_count - 1u] : NULL;
        const Slice first = word.length != 0u && word.bytes[0] != '#' && word.bytes[0] != '|' ? next_word(&line) : (Slice){ 0 };
        NameKind kind = NAME_KINDS;
        for (NameKind i = NAME_TO; i < NAME_KINDS; i += 1u)
        {
            kind = slice_compare(word, slice_of(name_kinds[i])) == 0 ? i : kind;
        }
        bool good = true;
        if (slice_starts(whole, slice_of("|")))
        {
            good = top;
            if (good)
            {
                const Slice said = slice_from(whole, whole.length > 1u ? 2u : 1u);
                text_add(&names.tops[names.top_count - 1u].text, said.bytes, said.length);
                text_add(&names.tops[names.top_count - 1u].text, "\n", 1u);
            }
        }
        else if (word.length == 0u || word.bytes[0] == '#')
        {
            good = true;
        }
        else if (slice_compare(word, slice_of("staged")) == 0)
        {
            good = first.length == 0u && names.section_count == 0u;
            names.staged = true;
        }
        else if (slice_compare(word, slice_of("units")) == 0)
        {
            good = first.length != 0u && names.section_count == 0u;
            for (Slice program = first; good && program.length != 0u; program = next_word(&line))
            {
                pairs_add(&names.programs, program, program);
            }
        }
        else if (slice_compare(word, slice_of("file")) == 0)
        {
            good = first.length != 0u && next_word(&line).length == 0u && section_of(&names, first) == NULL;
            names.sections = grown(names.sections, &names.section_capacity, names.section_count + 1u, sizeof(Section));
            names.sections[names.section_count] = (Section){ .file = first };
            names.section_count += 1u;
            top = false;
        }
        else if (slice_compare(word, slice_of("new")) == 0)
        {
            good = first.length != 0u && next_word(&line).length == 0u && top_of(&names, first) == NULL;
            names.tops = grown(names.tops, &names.top_capacity, names.top_count + 1u, sizeof(Top));
            names.tops[names.top_count] = (Top){ .file = first };
            text_add(&names.tops[names.top_count].text, "", 0u);
            names.top_count += 1u;
            top = true;
        }
        else if (section != NULL && kind != NAME_KINDS)
        {
            const bool to_file = kind == NAME_TO || kind == NAME_IN || kind == NAME_STATE;
            const bool reason = kind == NAME_HAND || kind == NAME_UNSEEN || kind == NAME_OUTSIDE;
            const bool without = kind == NAME_WITHOUT;
            const Slice file = to_file ? first : reason ? trimmed(line) : (Slice){ 0 };
            good = first.length != 0u && (!(to_file || reason || without) || line.length != 0u);
            for (Slice pattern = to_file || without ? next_word(&line) : first; good && pattern.length != 0u; pattern = reason ? (Slice){ 0 } : next_word(&line))
            {
                section->rules = grown(section->rules, &section->rule_capacity, section->rule_count + 1u, sizeof(NameRule));
                section->rules[section->rule_count] = (NameRule){ .kind = kind, .pattern = without ? first : pattern, .file = without ? pattern : file };
                section->rule_count += 1u;
            }
        }
        else if (section != NULL && (slice_compare(word, slice_of("decide")) == 0 || slice_compare(word, slice_of("size")) == 0))
        {
            const bool decides = word.length == strlen("decide");
            good = first.length != 0u;
            for (Slice value = first; good && value.length != 0u; value = next_word(&line))
            {
                const char* const equal = memchr(value.bytes, '=', value.length);
                good = equal != NULL && equal != value.bytes;
                const Slice name = slice_first(value, good ? (size_t)(equal - value.bytes) : 0u);
                const Slice number = slice_from(value, good ? name.length + 1u : value.length);
                const bool none = decides && slice_compare(number, slice_of("-")) == 0;
                good = good && (none || (number.length != 0u && strspn(number.bytes, "0123456789") >= number.length));
                if (good && decides)
                {
                    section->values.items = grown(section->values.items, &section->values.capacity, section->values.count + 1u, sizeof(Value));
                    section->values.items[section->values.count] = (Value){ .name = name, .number = none ? 0 : strtol(number.bytes, NULL, 10), .is_defined = !none, .is_asked = value.bytes == first.bytes };
                    section->values.count += 1u;
                }
                else if (good)
                {
                    pairs_add(&section->sizes, name, number);
                }
            }
        }
        else if (section != NULL && slice_compare(word, slice_of("means")) == 0)
        {
            const Slice meaning = next_word(&line);
            const bool is_static = slice_compare(meaning, slice_of("static")) == 0;
            good = first.length != 0u && (is_static || slice_compare(meaning, slice_of("inline")) == 0) && next_word(&line).length == 0u;
            pairs_add(is_static ? &section->meanings.statics : &section->meanings.inlines, first, meaning);
        }
        else if (section != NULL && slice_compare(word, slice_of("declare")) == 0)
        {
            good = first.length != 0u;
            pairs_add(&section->declares, first, next_word(&line));
        }
        else if (section != NULL && slice_compare(word, slice_of("include")) == 0)
        {
            good = first.length != 0u;
            for (Slice file = first; file.length != 0u; file = next_word(&line))
            {
                pairs_add(&section->includes, file, file);
            }
        }
        else
        {
            good = false;
        }
        if (!good)
        {
            die("%s:%zu: %s", path, number, wrong);
        }
    }
    pairs_sort(&names.programs);
    for (size_t i = 0u; i < names.section_count; i += 1u)
    {
        pairs_sort(&names.sections[i].meanings.statics);
        pairs_sort(&names.sections[i].meanings.inlines);
        pairs_sort(&names.sections[i].sizes);
    }
    return names;
}

static const NameRule* rule_of(const Section* section, NameKind kind, Slice name)
{
    const NameRule* rule = NULL;
    for (size_t i = 0u; rule == NULL && i < section->rule_count; i += 1u)
    {
        rule = section->rules[i].kind == kind && fits(section->rules[i].pattern, name) ? &section->rules[i] : NULL;
    }
    return rule;
}

// Whether a line says that the program BUILD no longer has NAME of the section's file.
static bool is_given_up(const Section* section, Slice build, Slice name)
{
    bool given = false;
    for (size_t i = 0u; !given && i < section->rule_count; i += 1u)
    {
        const NameRule* const rule = &section->rules[i];
        given = rule->kind == NAME_WITHOUT && fits(rule->pattern, build) && slice_compare(rule->file, name) == 0;
    }
    return given;
}

static bool has_rule(const Names* names, NameKind kind, Slice name)
{
    bool has = false;
    for (size_t s = 0u; !has && s < names->section_count; s += 1u)
    {
        has = rule_of(&names->sections[s], kind, name) != NULL;
    }
    return has;
}

// Where a name goes: its definition, and its declaration if a header has that.
typedef struct Place Place;
struct Place
{
    Slice home;   // empty if the list has no place
    Slice header; // or empty
    Slice state;  // where an object is defined, or empty
    bool gone;
    bool rest; // only the pattern of all other names fits
};

static Place place_of(const Names* names, const Section* section, Slice name)
{
    const NameRule* const to = rule_of(section, NAME_TO, name);
    const NameRule* const in = rule_of(section, NAME_IN, name);
    const NameRule* const state = rule_of(section, NAME_STATE, name);
    Place place = { .home = to != NULL ? to->file : (Slice){ 0 }, .header = in != NULL ? in->file : (Slice){ 0 }, .state = state != NULL ? state->file : (Slice){ 0 } };
    place.gone = rule_of(section, NAME_GONE, name) != NULL;
    place.rest = to == NULL || slice_compare(to->pattern, slice_of("*")) == 0;
    for (size_t i = 0u; i < names->places.count; i += 1u)
    {
        const bool own = slice_compare(names->places.items[i].old, name) == 0;
        place.home = own ? names->places.items[i].new : place.home;
        place.rest = place.rest && !own;
    }
    return place;
}

// The file that has what a piece gives.
static Slice place_for(const Place* place, Gives gives, bool is_inline)
{
    const bool defines = (gives == GIVES_BODY && !is_inline) || gives == GIVES_INITIALIZED || gives == GIVES_TENTATIVE;
    const bool object = gives == GIVES_INITIALIZED || gives == GIVES_TENTATIVE;
    return defines ? (object && place->state.length != 0u ? place->state : place->home) : place->header.length != 0u ? place->header : place->home;
}

// ---------------------------------------------------------------------------
// New files
// ---------------------------------------------------------------------------

typedef struct Output Output;
struct Output
{
    Slice path;
    Text text;
    const Code* code;          // whose branches are open
    size_t open;               // the innermost one, or BUSTER_RESTRUCTURE_NONE
    size_t behind;             // the last line of `code` that is in it
};

typedef struct Outputs Outputs;
struct Outputs
{
    Output* items;
    size_t count;
    size_t capacity;
};

static void output_line(Output* output, Slice line)
{
    text_add(&output->text, line.bytes, line.length);
    text_add(&output->text, "\n", 1u);
}

static void output_lines(Output* output, const Code* code, size_t first, size_t end)
{
    for (size_t i = first; i < end; i += 1u)
    {
        output_line(output, code->lines[i].text);
    }
}

// The comments in front of a directive go along once, however often it is repeated.
static void output_directive(Output* output, const Code* code, size_t* lead, size_t first, size_t last, bool* said)
{
    output_lines(output, code, *lead, last + 1u);
    *lead = first;
    *said = true;
}

static void output_close(Output* output, size_t until)
{
    Code* const code = (Code*)output->code;
    while (output->open != until)
    {
        Branch* const region = &code->branches[code->branches[output->open].region];
        output_directive(output, code, &region->end_lead, region->end_first, region->end_last, &region->end_said);
        output->open = region->parent;
    }
}

// Opens the branches around a piece that aren't open yet, and closes the others. Of an #if that is open already only the later branches follow. With
// `gap` an empty line stands in front of what is new. Whether it has opened any.
static bool output_open(Output* output, Code* code, size_t branch, bool gap)
{
    if (output->code != code)
    {
        if (output->code != NULL)
        {
            output_close(output, BUSTER_RESTRUCTURE_NONE);
        }
        output->code = code;
        output->open = BUSTER_RESTRUCTURE_NONE;
        output->behind = BUSTER_RESTRUCTURE_NONE;
    }
    size_t wanted[BUSTER_RESTRUCTURE_DEPTH];
    size_t depth = 0u;
    for (size_t at = branch; at != BUSTER_RESTRUCTURE_NONE; at = code->branches[at].parent)
    {
        if (depth == BUSTER_RESTRUCTURE_DEPTH)
        {
            die("too many conditions inside each other");
        }
        wanted[depth] = at;
        depth += 1u;
    }
    // What is open and stays: a branch that is wanted, or an earlier one of the same #if.
    size_t kept = output->open;
    size_t level = depth;
    bool found = false;
    while (!found)
    {
        level = depth;
        for (size_t i = 0u; kept != BUSTER_RESTRUCTURE_NONE && i < depth; i += 1u)
        {
            const Branch* const new = &code->branches[wanted[i]];
            level = new->region == code->branches[kept].region && new->order >= code->branches[kept].order ? i : level;
        }
        found = kept == BUSTER_RESTRUCTURE_NONE || level != depth;
        if (!found)
        {
            kept = code->branches[kept].parent;
        }
    }
    output_close(output, kept);
    const bool goes_on = kept != BUSTER_RESTRUCTURE_NONE && wanted[level] != kept;
    text_add(&output->text, "\n", gap && !goes_on ? 1u : 0u);
    for (size_t i = kept == BUSTER_RESTRUCTURE_NONE ? depth : level + 1u; i != 0u; i -= 1u)
    {
        const size_t new = wanted[i - 1u];
        size_t steps[256];
        size_t count = 0u;
        for (size_t at = new; at != BUSTER_RESTRUCTURE_NONE && at != output->open; at = code->branches[at].before)
        {
            if (count == sizeof(steps) / sizeof(steps[0]))
            {
                die("an #if has too many branches");
            }
            steps[count] = at;
            count += 1u;
        }
        for (; count != 0u; count -= 1u)
        {
            Branch* const step = &code->branches[steps[count - 1u]];
            output_directive(output, code, &step->lead, step->first, step->last, &step->said);
        }
        output->open = new;
    }
    return kept != branch;
}

static Output* output_of(Outputs* outputs, const Names* names, Slice path)
{
    Output* output = NULL;
    for (size_t i = 0u; i < outputs->count; i += 1u)
    {
        output = slice_compare(outputs->items[i].path, path) == 0 ? &outputs->items[i] : output;
    }
    if (output == NULL)
    {
        const Top* const top = top_of(names, path);
        if (top == NULL)
        {
            die("the list of names puts something into %.*s and doesn't say with `new` how that file begins", (int)path.length, path.bytes);
        }
        outputs->items = grown(outputs->items, &outputs->capacity, outputs->count + 1u, sizeof(Output));
        output = &outputs->items[outputs->count];
        *output = (Output){ .path = path, .open = BUSTER_RESTRUCTURE_NONE, .behind = BUSTER_RESTRUCTURE_NONE };
        outputs->count += 1u;
        text_add(&output->text, top->text.bytes, top->text.length);
    }
    return output;
}

// Begins a piece: its conditions, and what stands in front of it from a line on.
static void output_begin(Output* output, Code* code, const Piece* piece, size_t lead)
{
    const bool follows = output->code == code && output->behind + 1u == lead && lead != 0u;
    const bool opened = output_open(output, code, piece->branch, !follows);
    // Behind a directive there is no empty line, unless the file had one there.
    const bool own = piece->branch != BUSTER_RESTRUCTURE_NONE && lead == code->branches[piece->branch].last + 1u;
    while (opened && !own && lead < piece->first && trimmed(code->lines[lead].text).length == 0u)
    {
        lead += 1u;
    }
    output_lines(output, code, lead, piece->first);
    output->behind = piece->last;
}

// The words that a header's name loses where it is defined.
static const char* const restructure_static[] = { "static", "BUSTER_MAYBE_UNUSED" };

// Where the head of a definition ends: at its first bracket, `=` or `;` that isn't inside of others.
static void head_end(const Code* code, const Piece* piece, size_t* line, size_t* at)
{
    size_t depth = 0u;
    bool found = false;
    *line = piece->last;
    *at = code->lines[piece->last].text.length;
    for (size_t i = piece->first; !found && i <= piece->last; i += 1u)
    {
        const Slice text = { code->lines[i].code, code->lines[i].text.length };
        for (size_t k = 0u; !found && k < text.length; k += 1u)
        {
            const char c = text.bytes[k];
            found = depth == 0u && (c == '{' || c == '=' || c == ';');
            depth += c == '(' || c == '[' ? 1u : 0u;
            depth -= (c == ')' || c == ']') && depth != 0u ? 1u : 0u;
            *line = found ? i : *line;
            *at = found ? k : *at;
        }
    }
}

// A line of a definition's head up to `end`. If it is bare, it has no `static`, and what was taken off goes to `taken`. Otherwise it has `static` for each
// macro that stands for that. `others` has words that stand in place of some.
static Slice head_line(const Code* code, const CodeLine* line, size_t end, bool bare, const Pairs* others, Text* taken)
{
    Text text = { 0 };
    text_add(&text, "", 0u);
    for (size_t at = 0u; at < end;)
    {
        const Slice rest = { line->code + at, end - at };
        const size_t length = at == 0u || !is_word_byte(line->code[at - 1u]) ? word_length(rest) : 0u;
        const Slice word = slice_first(rest, length);
        const Pair* const meant = length != 0u && code->meanings != NULL ? pairs_find(&code->meanings->statics, word) : NULL;
        bool drops = bare && meant != NULL;
        const Pair* other = bare ? NULL : meant;
        for (size_t i = 0u; length != 0u && bare && i < sizeof(restructure_static) / sizeof(restructure_static[0]); i += 1u)
        {
            drops = drops || slice_compare(word, slice_of(restructure_static[i])) == 0;
        }
        for (size_t i = 0u; length != 0u && others != NULL && i < others->count; i += 1u)
        {
            other = slice_compare(word, others->items[i].old) == 0 ? &others->items[i] : other;
        }
        if (drops || other != NULL)
        {
            const Slice new = other != NULL ? other->new : (Slice){ 0 };
            text_add(&text, new.bytes, new.length);
            at += length;
            at += new.length == 0u ? slice_spaces(slice_from(rest, length)) : 0u;
            if (taken != NULL && drops)
            {
                text_add(taken, word.bytes, word.length);
                text_add(taken, " ", 1u);
            }
        }
        else
        {
            const size_t step = length != 0u ? length : 1u;
            text_add(&text, line->text.bytes + at, step);
            at += step;
        }
    }
    return (Slice){ text.bytes, text.length };
}

// A piece's lines as they are, but for `static` in the head: it isn't there where a header declares the name, and it stands for a macro that means it.
static Text piece_text(const Code* code, const Piece* piece, bool bare, Text* taken)
{
    Text text = { 0 };
    text_add(&text, "", 0u);
    size_t head = piece->first;
    size_t at = 0u;
    const bool has_linkage = piece->gives == GIVES_BODY || piece->gives == GIVES_PROTOTYPE || piece->gives == GIVES_INITIALIZED || piece->gives == GIVES_TENTATIVE;
    const bool reads = bare || (has_linkage && code->meanings != NULL && code->meanings->statics.count != 0u);
    if (reads)
    {
        head_end(code, piece, &head, &at);
    }
    for (size_t i = piece->first; i <= piece->last; i += 1u)
    {
        const bool in_head = reads && i <= head;
        const Slice whole = code->lines[i].text;
        const Slice line = in_head ? head_line(code, &code->lines[i], i == head ? at : whole.length, bare, NULL, taken) : whole;
        // A line that had nothing but these words goes.
        if (!in_head || i == head || trimmed(line).length != 0u || trimmed(whole).length == 0u)
        {
            text_add(&text, line.bytes, line.length);
            text_add(&text, whole.bytes + (in_head && i == head ? at : whole.length), in_head && i == head ? whole.length - at : 0u);
            text_add(&text, "\n", 1u);
        }
    }
    return text;
}

static void output_piece(Output* output, Code* code, const Piece* piece, bool bare, size_t lead, Text* taken)
{
    const Text text = piece_text(code, piece, bare, taken);
    output_begin(output, code, piece, lead);
    text_add(&output->text, text.bytes, text.length);
}

// Writes the declaration of what a piece defines. `lead` is where its comments begin, or its first line if they stay with the definition. Returns whether a
// table has the brackets that its size goes into, if the list says one.
static bool output_declaration(Output* output, Code* code, const Piece* piece, const Section* section, size_t lead)
{
    size_t head = 0u;
    size_t at = 0u;
    head_end(code, piece, &head, &at);
    output_begin(output, code, piece, lead);
    Text text = { 0 };
    text_add(&text, "", 0u);
    for (size_t i = piece->first; i <= head; i += 1u)
    {
        const Slice line = head_line(code, &code->lines[i], i == head ? at : code->lines[i].text.length, true, &section->declares, NULL);
        if (trimmed(line).length != 0u)
        {
            text_add(&text, "\n", text.length != 0u ? 1u : 0u);
            text_add(&text, line.bytes, line.length);
        }
    }
    const Slice all = trimmed((Slice){ text.bytes, text.length });
    const bool object = piece->gives != GIVES_BODY && !slice_starts(all, slice_of("extern "));
    const Pair* const size = pairs_find(&section->sizes, piece->name);
    const char* const open = size != NULL ? memmem(all.bytes, all.length, "[]", 2u) : NULL;
    const size_t before = open != NULL ? (size_t)(open - all.bytes) + 1u : all.length;
    const Slice number = open != NULL ? size->new : (Slice){ 0 };
    output_line(output, slice_of(formatted("%s%.*s%.*s%.*s;", object ? "extern " : "", (int)before, all.bytes, (int)number.length, number.bytes, (int)(all.length - before), all.bytes + before)));
    return size == NULL || open != NULL;
}

// The text of a new file, with no more than one empty line at a place and none at its end.
static Slice output_text(Output* output)
{
    if (output->code != NULL)
    {
        output_close(output, BUSTER_RESTRUCTURE_NONE);
    }
    Text text = { 0 };
    Slice rest = { output->text.bytes, output->text.length };
    size_t empty = 0u;
    for (Slice line; slice_line(&rest, &line);)
    {
        const bool blank = trimmed(line).length == 0u;
        if (!blank)
        {
            text_add(&text, "\n", empty != 0u && text.length != 0u ? 1u : 0u);
            text_add(&text, line.bytes, line.length);
            text_add(&text, "\n", 1u);
        }
        empty = blank ? empty + 1u : 0u;
    }
    return (Slice){ text.bytes, text.length };
}

// ---------------------------------------------------------------------------
// The move of definitions
// ---------------------------------------------------------------------------

// What the commit that a branch started from has, so that what the branch itself has changed can be told from it.
typedef struct Learned Learned;
struct Learned
{
    bool learns;
    bool compares;
    Pairs names; // each name of an old file: FILE\nNAME
    Pairs words; // what a definition loses, by FILE\nNAME KIND
    Pairs lines; // text without a place, FILE\nLINE, with the line's number
    Pairs later; // files of the list that came after the commit that the branch started from
};

// Whether a piece defines what a header can declare.
static bool piece_defines(const Piece* piece)
{
    return (piece->gives == GIVES_BODY && !piece->is_inline) || piece->gives == GIVES_INITIALIZED || piece->gives == GIVES_TENTATIVE;
}

// Whether a piece loses `static`, because a header declares its name.
static bool piece_is_bare(const Place* place, const Piece* piece)
{
    return place->header.length != 0u && (piece_defines(piece) || piece->gives == GIVES_PROTOTYPE);
}

static bool gives_definition(Gives gives)
{
    return gives == GIVES_BODY || gives == GIVES_TYPE || gives == GIVES_ALIAS || gives == GIVES_INITIALIZED || gives == GIVES_TENTATIVE || gives == GIVES_MACRO;
}

static void lines_drop(const Code* code, size_t first, size_t end, Pairs* dropped)
{
    for (size_t i = first; i < end; i += 1u)
    {
        const Slice text = trimmed(code->lines[i].text);
        if (text.length != 0u)
        {
            pairs_add(dropped, slice_of(formatted("%.*s\n%.*s", (int)code->path.length, code->path.bytes, (int)text.length, text.bytes)), slice_of(formatted("%zu", code->lines[i].number)));
        }
    }
}

// Names what is in one of two sorted lists and not in the other. A list can have a text more than once.
static size_t pairs_differ(const Pairs* old, const Pairs* new)
{
    size_t count = 0u;
    size_t i = 0u;
    size_t k = 0u;
    while (i < old->count || k < new->count)
    {
        const int order = i == old->count ? 1 : k == new->count ? -1 : pair_order(&old->items[i], &new->items[k]);
        const Pair* const pair = order < 0 ? &old->items[i] : &new->items[k];
        if (order != 0)
        {
            const char* const split = memchr(pair->old.bytes, '\n', pair->old.length);
            const size_t path = (size_t)(split - pair->old.bytes);
            fprintf(stderr, "restructure: %.*s%s%.*s: %s `%.*s`, which has no place after the move\n", (int)path, pair->old.bytes, order > 0 ? ":" : "", order > 0 ? (int)pair->new.length : 0, pair->new.bytes,
                    order < 0 ? "your branch has taken away" : "your branch has added", (int)(pair->old.length - path - 1u), split + 1);
            count += 1u;
        }
        i += order <= 0 ? 1u : 0u;
        k += order >= 0 ? 1u : 0u;
    }
    return count;
}

// The #include lines that stand for one of an old file, in the form that it had.
static bool write_include(const Names* names, Slice file, Slice line, Text* output)
{
    const Slice quoted = quoted_include(line);
    const char* const open = quoted.length == 0u ? memchr(line.bytes, '<', line.length) : NULL;
    const char* const close = open != NULL ? memchr(open, '>', line.length - (size_t)(open - line.bytes)) : NULL;
    const Slice bracket = close != NULL ? (Slice){ open + 1, (size_t)(close - open) - 1u } : (Slice){ 0 };
    Slice rest;
    const bool asks = directive_of(trimmed(line), &rest) == DIRECTIVE_OTHER && (quoted.length != 0u || slice_starts(bracket, slice_of("buster/")) || slice_starts(bracket, slice_of("tests/")));
    const char* const path = !asks ? "" : quoted.length != 0u ? joined_path(directory_of(file), quoted) : formatted("src/%.*s", (int)bracket.length, bracket.bytes);
    const Section* const section = asks ? section_of(names, slice_of(path)) : NULL;
    const bool other = section != NULL && section->includes.count != 0u && !(section->includes.count == 1u && slice_compare(section->includes.items[0].old, section->file) == 0);
    for (size_t i = 0u; other && i < section->includes.count; i += 1u)
    {
        const Slice new = section->includes.items[i].old;
        const size_t before = (size_t)((quoted.length != 0u ? quoted.bytes : bracket.bytes) - line.bytes) - 1u;
        const Slice after = slice_from(line, before + 2u + (quoted.length != 0u ? quoted.length : bracket.length));
        text_add(output, line.bytes, before);
        const char* const name = quoted.length != 0u ? formatted("\"%s\"", relative_path(directory_of(file), new)) : formatted("<%.*s>", (int)new.length - 4, new.bytes + 4);
        text_add(output, name, strlen(name));
        text_add(output, after.bytes, i == 0u ? after.length : 0u);
        text_add(output, "\n", 1u);
    }
    return other;
}

// Puts the pieces of one old file where they go. Returns the number of problems, which it names.
static size_t section_move(const Names* names, const Section* section, Code* code, Outputs* outputs, Pairs* seen, Pairs* words, Pairs* dropped, const Learned* learned)
{
    size_t wrong = 0u;
    if (code->problems.length != 0u)
    {
        fprintf(stderr, "%s", code->problems.bytes);
        wrong += 1u;
    }
    lines_drop(code, 0u, code->top, dropped);
    Pairs declared = { 0 };
    for (size_t i = 0u; i < code->piece_count; i += 1u)
    {
        const Gives gives = code->pieces[i].gives;
        if (gives == GIVES_PROTOTYPE || gives == GIVES_EXTERN)
        {
            pairs_add(&declared, code->pieces[i].name, code->pieces[i].name);
        }
    }
    pairs_sort(&declared);
    Slice near = { 0 }; // where the piece before this one went, which an assertion goes with
    for (size_t i = 0u; i < code->piece_count; i += 1u)
    {
        const Piece piece = code->pieces[i];
        const size_t number = code->lines[piece.first].number;
        const Place place = place_of(names, section, piece.name);
        const Slice file = piece.gives == GIVES_ASSERTION ? near : place_for(&place, piece.gives, piece.is_inline);
        if (piece.gives == GIVES_OTHER || (piece.name.length != 0u && place.gone))
        {
            lines_drop(code, piece.lead, piece.last + 1u, dropped);
        }
        else if (piece.gives == GIVES_UNKNOWN)
        {
            fprintf(stderr, "restructure: %.*s:%zu: this definition has no name that I can find: %.*s\n", (int)code->path.length, code->path.bytes, number, (int)code->lines[piece.first].text.length,
                    code->lines[piece.first].text.bytes);
            wrong += 1u;
        }
        else if (file.length == 0u)
        {
            fprintf(stderr, "restructure: %.*s:%zu: %.*s has no place. Say where it goes with --place %.*s=FILE\n", (int)code->path.length, code->path.bytes, number, (int)piece.name.length, piece.name.bytes,
                    (int)piece.name.length, piece.name.bytes);
            wrong += 1u;
        }
        else
        {
            const Slice key = slice_of(formatted("%.*s\n%.*s", (int)code->path.length, code->path.bytes, (int)piece.name.length, piece.name.bytes));
            const bool bare = piece_is_bare(&place, &piece);
            const bool object = piece.gives == GIVES_INITIALIZED || piece.gives == GIVES_TENTATIVE;
            const bool declares = bare && piece_defines(&piece) && pairs_find(&declared, piece.name) == NULL;
            if (declares && !output_declaration(output_of(outputs, names, place.header), code, &piece, section, object ? piece.lead : piece.first))
            {
                fprintf(stderr, "restructure: %.*s:%zu: %.*s has no `[]` for the size that the list says\n", (int)code->path.length, code->path.bytes, number, (int)piece.name.length, piece.name.bytes);
                wrong += 1u;
            }
            Text taken = { 0 };
            text_add(&taken, "", 0u);
            output_piece(output_of(outputs, names, file), code, &piece, bare, declares && object ? piece.first : piece.lead, &taken);
            if (bare)
            {
                pairs_add(words, slice_of(formatted("%s %s", key.bytes, gives_names[piece.gives])), slice_of(formatted("%s\n%zu", taken.bytes, number)));
            }
            if (learned->compares && gives_definition(piece.gives) && pairs_find(&learned->names, key) == NULL)
            {
                printf("new: %.*s of %.*s:%zu %s %.*s\n", (int)piece.name.length, piece.name.bytes, (int)code->path.length, code->path.bytes, number, place.rest ? "fits no name of the list and stays in" : "goes to", (int)file.length,
                       file.bytes);
            }
            pairs_add(seen, key, piece.name);
            near = file;
        }
    }
    lines_drop(code, code->tail, code->line_count, dropped);
    return wrong;
}

// Names the definitions that lose other words than in the commit that the branch started from.
static size_t words_differ(const Pairs* old, const Pairs* new)
{
    size_t count = 0u;
    for (size_t i = 0u; i < new->count; i += 1u)
    {
        const Pair* const before = pairs_find(old, new->items[i].old);
        Slice was = before != NULL ? before->new : new->items[i].new;
        Slice now = new->items[i].new;
        Slice was_words;
        Slice now_words;
        if (slice_line(&was, &was_words) && slice_line(&now, &now_words) && slice_compare(was_words, now_words) != 0)
        {
            Slice name = new->items[i].old;
            Slice path;
            (void)slice_line(&name, &path);
            fprintf(stderr, "restructure: %.*s:%.*s: your branch gives the %.*s `%.*s`where it had `%.*s`, which has no place after the move\n", (int)path.length, path.bytes, (int)now.length, now.bytes, (int)name.length, name.bytes,
                    (int)now_words.length, now_words.bytes, (int)was_words.length, was_words.bytes);
            count += 1u;
        }
    }
    return count;
}

// The lists of names, in the order of their moves. A later one starts from the files that those before it have made.
#define BUSTER_RESTRUCTURE_LISTS 2u
#define BUSTER_RESTRUCTURE_NAMES "src/buster/tools/ci/restructure.names"
static const char* const restructure_lists[BUSTER_RESTRUCTURE_LISTS] = { BUSTER_RESTRUCTURE_NAMES, "src/buster/tools/ci/restructure.linker.names" };

// The files of `root`, sorted.
static void tree_files(Tree* tree, const char* root)
{
    tree_list(tree, root);
    size_t at = 0u;
    for (Slice path; tree_next(tree, &at, &path);)
    {
        pairs_add(&tree->files, path, path);
    }
    pairs_sort(&tree->files);
}

// Whether a list's definitions have moved: the new files that no old one has are there once it is done.
static bool names_moved(const Tree* tree, const Names* names)
{
    size_t there = 0u;
    size_t made = 0u;
    for (size_t i = 0u; i < names->top_count; i += 1u)
    {
        const bool new = section_of(names, names->tops[i].file) == NULL;
        made += new ? 1u : 0u;
        there += new && pairs_find(&tree->files, names->tops[i].file) != NULL ? 1u : 0u;
    }
    return there != 0u && there == made;
}

// Whether a list behind the one at INDEX has moved. Then that one has too, even if some of the files that it made have gone since.
static bool later_moved(const char* root, const Names* lists, size_t count, size_t index)
{
    Tree tree = { 0 };
    tree_files(&tree, root);
    bool moved = false;
    for (size_t i = index + 1u; !moved && i < count; i += 1u)
    {
        moved = names_moved(&tree, &lists[i]);
    }
    return moved;
}

// Moves the definitions of `root` by the list of names, which stands at LIST_PATH in the tree, or somewhere else if that is NULL. It writes only if nothing is
// wrong. Returns the number of problems, which it names.
static size_t apply_names(const char* root, const Names* names, const char* list_path, Learned* learned)
{
    Tree tree = { 0 };
    tree_files(&tree, root);
    size_t wrong = 0u;
    if (names_moved(&tree, names))
    {
        printf("restructure: the definitions have moved already\n");
    }
    else
    {
        Outputs outputs = { 0 };
        Pairs seen = { 0 };
        Pairs words = { 0 };
        Pairs dropped = { 0 };
        for (size_t i = 0u; i < names->top_count; i += 1u)
        {
            (void)output_of(&outputs, names, names->tops[i].file);
        }
        size_t pieces = 0u;
        Code* const codes = calloc(names->section_count + 1u, sizeof(Code));
        for (size_t i = 0u; codes != NULL && i < names->section_count; i += 1u)
        {
            const Section* const section = &names->sections[i];
            Text text = { 0 };
            const bool absent = pairs_find(&tree.files, section->file) == NULL;
            if (absent && learned->learns)
            {
                pairs_add(&learned->later, section->file, section->file);
            }
            if (absent && (learned->learns || (learned->compares && pairs_find(&learned->later, section->file) != NULL)))
            {
                // The branch doesn't know this file, so all of it comes with the merge.
                continue;
            }
            if (absent || !file_read(formatted("%s/%.*s", root, (int)section->file.length, section->file.bytes), &text))
            {
                fprintf(stderr, "restructure: %.*s isn't there\n", (int)section->file.length, section->file.bytes);
                wrong += 1u;
            }
            codes[i] = code_read(section->file, (Slice){ text.bytes, text.length }, &section->values, &section->meanings, &dropped);
            wrong += section_move(names, section, &codes[i], &outputs, &seen, &words, &dropped, learned);
            pieces += codes[i].piece_count;
        }
        // The texts are complete once nothing more can be opened in them. What is still unsaid of the conditions then has no place.
        Pairs texts = { 0 };
        for (size_t i = 0u; i < outputs.count; i += 1u)
        {
            pairs_add(&texts, outputs.items[i].path, output_text(&outputs.items[i]));
        }
        for (size_t i = 0u; codes != NULL && i < names->section_count; i += 1u)
        {
            for (size_t b = 0u; b < codes[i].branch_count; b += 1u)
            {
                const Branch* const branch = &codes[i].branches[b];
                lines_drop(&codes[i], branch->lead, branch->said ? branch->lead : branch->last + 1u, &dropped);
                lines_drop(&codes[i], branch->end_lead, branch->region != b || branch->end_said ? branch->end_lead : branch->end_last + 1u, &dropped);
            }
        }
        for (size_t i = 0u; i < outputs.count; i += 1u)
        {
            const Slice path = outputs.items[i].path;
            wrong += section_of(names, path) != NULL || place_is_free(root, path, path) ? 0u : 1u;
        }
        // The files that include an old one.
        const size_t new_count = texts.count;
        for (size_t i = 0u; i < tree.files.count; i += 1u)
        {
            const Slice path = tree.files.items[i].old;
            Text text = { 0 };
            Text output = { 0 };
            bool changed = false;
            struct stat status;
            const char* const place = formatted("%s/%.*s", root, (int)path.length, path.bytes);
            const bool reads = is_source(path) && !is_sample(path) && section_of(names, path) == NULL && lstat(place, &status) == 0 && S_ISREG(status.st_mode) && file_read(place, &text);
            Slice rest = { text.bytes, reads ? text.length : 0u };
            for (Slice line; slice_line(&rest, &line);)
            {
                const bool other = write_include(names, path, line, &output);
                text_add(&output, line.bytes, other ? 0u : line.length);
                text_add(&output, "\n", other ? 0u : 1u);
                changed = changed || other;
            }
            if (changed)
            {
                pairs_add(&texts, path, (Slice){ output.bytes, output.length });
            }
        }
        pairs_sort(&seen);
        pairs_sort(&words);
        pairs_sort(&dropped);
        if (learned->learns)
        {
            learned->names = seen;
            learned->words = words;
            learned->lines = dropped;
            pairs_sort(&learned->later);
        }
        else if (learned->compares && wrong == 0u)
        {
            const size_t changes = pairs_differ(&learned->lines, &dropped) + words_differ(&learned->words, &words);
            if (changes != 0u)
            {
                fprintf(stderr, "restructure: take these changes back, merge, and make them again in the new files\n");
            }
            wrong += changes;
        }
        if (wrong == 0u)
        {
            Text touched = { 0 };
            for (size_t i = 0u; i < names->section_count; i += 1u)
            {
                const Slice path = names->sections[i].file;
                if (top_of(names, path) == NULL)
                {
                    const char* const place = formatted("%s/%.*s", root, (int)path.length, path.bytes);
                    if (unlink(place) != 0)
                    {
                        die("can't remove %s: %s", place, strerror(errno));
                    }
                    pathspec_add(&touched, path);
                }
            }
            for (size_t i = 0u; i < texts.count; i += 1u)
            {
                const Slice path = texts.items[i].old;
                const char* const place = formatted("%s/%.*s", root, (int)path.length, path.bytes);
                struct stat status;
                const mode_t mode = lstat(place, &status) == 0 ? status.st_mode & 07777u : 0644u;
                file_write(place, texts.items[i].new, mode);
                pathspec_add(&touched, path);
            }
            // The list is in force from now on.
            Text list = { 0 };
            const char* const place = list_path != NULL ? formatted("%s/%s", root, list_path) : NULL;
            if (names->staged && place != NULL && file_read(place, &list))
            {
                Text text = { 0 };
                Slice rest = { list.bytes, list.length };
                for (Slice line; slice_line(&rest, &line);)
                {
                    const bool staged = slice_compare(trimmed(line), slice_of("staged")) == 0;
                    text_add(&text, line.bytes, staged ? 0u : line.length);
                    text_add(&text, "\n", staged ? 0u : 1u);
                }
                file_write(place, (Slice){ text.bytes, text.length }, 0644);
                pathspec_add(&touched, slice_of(list_path));
            }
            git_checked(root, (Slice){ touched.bytes, touched.length }, (char*[]){ "--literal-pathspecs", "add", "--all", "--force", "--pathspec-from-file=-", "--pathspec-file-nul", NULL });
            // What the list replaces, such as the old files' beginnings, and what it leaves out. Whoever applies it has to know.
            for (size_t i = 0u; !learned->learns && !learned->compares && i < dropped.count; i += 1u)
            {
                Slice text = dropped.items[i].old;
                Slice path;
                (void)slice_line(&text, &path);
                printf("dropped: %.*s:%.*s: %.*s\n", (int)path.length, path.bytes, (int)dropped.items[i].new.length, dropped.items[i].new.bytes, (int)text.length, text.bytes);
            }
            printf("restructure: %zu pieces of %zu files moved into %zu, %zu other files include them, %zu lines dropped\n", pieces, names->section_count, new_count, texts.count - new_count, dropped.count);
        }
        free(codes);
    }
    return wrong;
}

// What the beginnings of the new files define, which the old ones never had, each with its file.
static Pairs tops_define(const Names* names)
{
    Pairs defined = { 0 };
    for (size_t i = 0u; i < names->top_count; i += 1u)
    {
        const Values none = { 0 };
        Pairs dropped = { 0 };
        const Code code = code_read(names->tops[i].file, (Slice){ names->tops[i].text.bytes, names->tops[i].text.length }, &none, NULL, &dropped);
        for (size_t p = 0u; p < code.piece_count; p += 1u)
        {
            // `typedef struct X X;` for a structure of a later header is a definition too, though of nothing but a name.
            const bool alias = code.pieces[p].gives == GIVES_NAME && code.pieces[p].alias.length != 0u;
            if (gives_definition(code.pieces[p].gives) || alias)
            {
                pairs_add(&defined, alias ? code.pieces[p].alias : code.pieces[p].name, names->tops[i].file);
            }
        }
    }
    pairs_sort(&defined);
    return defined;
}

// Whether the beginning of FILE defines NAME. The same definition in any other file isn't excused by it.
static bool top_defines(const Pairs* tops, Slice name, Slice file)
{
    bool defines = false;
    for (size_t i = 0u; !defines && i < tops->count; i += 1u)
    {
        defines = slice_compare(tops->items[i].old, name) == 0 && slice_compare(tops->items[i].new, file) == 0;
    }
    return defines;
}

// Names each definition that stands in a file which it has left.
static size_t check_names(const char* root, const Names* names)
{
    size_t wrong = 0u;
    // What the list itself puts at the top of a new file is in its place there.
    const Pairs tops = tops_define(names);
    for (size_t i = 0u; !names->staged && i < names->section_count; i += 1u)
    {
        const Section* const section = &names->sections[i];
        Text text = { 0 };
        const bool there = file_read(formatted("%s/%.*s", root, (int)section->file.length, section->file.bytes), &text);
        const bool gone = top_of(names, section->file) == NULL;
        const Values none = { 0 };
        Pairs dropped = { 0 };
        const Code code = code_read(section->file, (Slice){ text.bytes, there ? text.length : 0u }, &none, &section->meanings, &dropped);
        for (size_t p = 0u; p < code.piece_count; p += 1u)
        {
            const Piece* const piece = &code.pieces[p];
            const Place place = place_of(names, section, piece->name);
            const Slice file = place_for(&place, piece->gives, piece->is_inline);
            const bool left = gives_definition(piece->gives) && !place.gone && !top_defines(&tops, piece->name, section->file) && (gone || (file.length != 0u && slice_compare(file, section->file) != 0));
            if (left)
            {
                printf("restructure: %.*s:%zu: %.*s has left this file. %s%.*s\n", (int)section->file.length, section->file.bytes, code.lines[piece->first].number, (int)piece->name.length, piece->name.bytes,
                       file.length != 0u ? "It belongs in " : "docs/modules.md says which module it belongs to", (int)file.length, file.bytes);
            }
            wrong += left ? 1u : 0u;
        }
        if (there && gone && code.piece_count == 0u)
        {
            printf("restructure: %.*s is gone\n", (int)section->file.length, section->file.bytes);
            wrong += 1u;
        }
    }
    return wrong;
}

// Prints the pieces of a file, for whoever writes a list. MEANINGS are those that a list has for the file already, or NULL. Returns whether each has a name.
static bool print_cut(const char* path, const Meanings* meanings)
{
    Text text;
    if (!file_read(path, &text))
    {
        die("can't read %s", path);
    }
    const Values none = { 0 };
    Pairs dropped = { 0 };
    const Code code = code_read(slice_of(path), (Slice){ text.bytes, text.length }, &none, meanings, &dropped);
    bool named = code.problems.length == 0u;
    for (size_t i = 0u; i < code.piece_count; i += 1u)
    {
        const Piece* const piece = &code.pieces[i];
        printf("%zu-%zu %s%s %.*s\n", code.lines[piece->first].number, code.lines[piece->last].number, piece->is_inline ? "inline " : "", gives_names[piece->gives], (int)piece->name.length, piece->name.bytes);
        named = named && piece->gives != GIVES_UNKNOWN;
    }
    fprintf(stderr, "%s", code.problems.length != 0u ? code.problems.bytes : "");
    return named;
}

// ---------------------------------------------------------------------------
// account
// ---------------------------------------------------------------------------

// A line of `modules raw` about a definition or a declaration.
typedef struct Row Row;
struct Row
{
    Slice build; // a program, or one unit of it
    Slice unit;
    Slice file;
    size_t first;
    size_t last;
    size_t line; // the name's, 0 for an assertion
    Gives gives;
    bool is_inline;
    bool external;
    Slice name;
};

typedef struct Rows Rows;
struct Rows
{
    Row* items;
    size_t count;
    size_t capacity;
};

static size_t number_of(Slice* text)
{
    size_t number = 0u;
    while (text->length != 0u && text->bytes[0] >= '0' && text->bytes[0] <= '9')
    {
        number = number * 10u + (size_t)(text->bytes[0] - '0');
        *text = slice_from(*text, 1u);
    }
    return number;
}

// The rows of some files, and the names of all builds.
static int pair_whole_order(const void* a, const void* b)
{
    const int order = pair_order(a, b);
    return order != 0 ? order : slice_compare(((const Pair*)a)->new, ((const Pair*)b)->new);
}

// The part of a build's name that all units of its program have, or an empty slice for a program of one unit.
static Slice units_of(Slice build)
{
    const char* const slash = memchr(build.bytes, '/', build.length);
    return slice_first(build, slash != NULL ? (size_t)(slash - build.bytes) : 0u);
}

// Of several entries with the same text the first one stays, in a sorted list.
static void pairs_unique(Pairs* pairs)
{
    size_t kept = 0u;
    for (size_t i = 0u; i < pairs->count; i += 1u)
    {
        if (kept == 0u || pair_whole_order(&pairs->items[kept - 1u], &pairs->items[i]) != 0)
        {
            pairs->items[kept] = pairs->items[i];
            kept += 1u;
        }
    }
    pairs->count = kept;
}

// clang's rows about some files. `units` gets the names of what clang has parsed, and `builds` the same, but for the programs whose units count together.
static Rows rows_read(const char* path, const Pairs* files, const Pairs* programs, Pairs* builds, Pairs* units)
{
    static const char* const words[] = { "body", "prototype", "type", "name", "typedef", "initialized", "tentative", "extern", "text", "assertion" };
    Rows rows = { 0 };
    Text* const text = calloc(1u, sizeof(Text));
    if (text == NULL || !file_read(path, text))
    {
        die("can't read %s", path);
    }
    Slice rest = { text->bytes, text->length };
    Slice last_unit = { 0 };
    for (Slice line; slice_line(&rest, &line);)
    {
        Row row = { .gives = GIVES_KINDS };
        row.unit = next_word(&line);
        row.build = pairs_find(programs, units_of(row.unit)) != NULL ? units_of(row.unit) : row.unit;
        row.file = next_word(&line);
        Slice span = next_word(&line);
        row.first = number_of(&span);
        const bool item = span.length > 1u && span.bytes[0] == '-';
        if (item && slice_compare(row.unit, last_unit) != 0)
        {
            last_unit = row.unit;
            pairs_add(builds, row.build, row.build);
            pairs_add(units, row.unit, row.unit);
        }
        if (item && pairs_find(files, row.file) != NULL)
        {
            span = slice_from(span, 1u);
            row.last = number_of(&span);
            Slice place = next_word(&line);
            row.line = number_of(&place);
            const Slice kind = next_word(&line);
            const Slice gives = next_word(&line);
            row.external = slice_compare(next_word(&line), slice_of("external")) == 0;
            row.name = next_word(&line);
            row.is_inline = slice_compare(kind, slice_of("inline")) == 0;
            for (size_t i = 0u; i < sizeof(words) / sizeof(words[0]); i += 1u)
            {
                row.gives = slice_compare(gives, slice_of(words[i])) == 0 ? (Gives)i : row.gives;
            }
            // clang says `body` of a function and of a type.
            row.gives = row.gives == GIVES_BODY && slice_compare(kind, slice_of("type")) == 0 ? GIVES_TYPE : row.gives;
            // A structure without a name is a part of the object or the typedef that it stands in.
            const bool inside = slice_compare(gives, slice_of("inside")) == 0 || (row.gives == GIVES_TYPE && slice_compare(row.name, slice_of("unnamed")) == 0);
            if (row.name.length == 0u || (row.gives == GIVES_KINDS && !inside))
            {
                die("%s has a line that `modules raw` of this revision doesn't write", path);
            }
            if (!inside)
            {
                rows.items = grown(rows.items, &rows.capacity, rows.count + 1u, sizeof(Row));
                rows.items[rows.count] = row;
                rows.count += 1u;
            }
        }
    }
    pairs_sort(builds);
    pairs_unique(builds);
    pairs_sort(units);
    pairs_unique(units);
    return rows;
}

// Whether a piece is what clang calls so. `typedef struct X X;` is a name and a typedef, and so is a typedef with a body.
static bool piece_is(const Code* code, const Piece* piece, const Row* row)
{
    const size_t line = row->gives == GIVES_ASSERTION ? row->first : row->line;
    const bool named = row->gives == GIVES_ASSERTION || slice_compare(piece->name, row->name) == 0 || (row->gives == GIVES_ALIAS && slice_compare(piece->alias, row->name) == 0);
    const bool same = piece->gives == row->gives || (row->gives == GIVES_ALIAS && piece->alias.length != 0u);
    return named && same && code->lines[piece->first].number <= line && line <= code->lines[piece->last].number;
}

// The files of one tree that the account is about, each cut once for every value that its conditions can have.
typedef struct Cuts Cuts;
struct Cuts
{
    Code* items;
    size_t count;
    size_t capacity;
    bool** seen; // for each file's pieces, whether clang has them
    bool is_old; // of the tree before the move
};

static void cuts_add(Cuts* cuts, Code code)
{
    size_t capacity = cuts->capacity;
    cuts->items = grown(cuts->items, &cuts->capacity, cuts->count + 1u, sizeof(Code));
    cuts->seen = grown(cuts->seen, &capacity, cuts->count + 1u, sizeof(bool*));
    cuts->items[cuts->count] = code;
    cuts->seen[cuts->count] = calloc(code.piece_count + 1u, sizeof(bool));
    if (cuts->seen[cuts->count] == NULL)
    {
        die("out of memory");
    }
    cuts->count += 1u;
}

// The piece that a row is about, as the first cut has it that agrees, or NULL.
static const Piece* cuts_piece(const Cuts* cuts, const Row* row, const Code** code)
{
    const Piece* found = NULL;
    for (size_t c = 0u; found == NULL && c < cuts->count; c += 1u)
    {
        const Code* const cut = &cuts->items[c];
        for (size_t p = 0u; found == NULL && slice_compare(cut->path, row->file) == 0 && p < cut->piece_count; p += 1u)
        {
            found = piece_is(cut, &cut->pieces[p], row) ? &cut->pieces[p] : NULL;
            *code = found != NULL ? cut : *code;
        }
    }
    return found;
}

static Text tree_text(const char* root, Slice path)
{
    Text text;
    if (!file_read(formatted("%s/%.*s", root, (int)path.length, path.bytes), &text))
    {
        die("can't read %.*s in %s", (int)path.length, path.bytes, root);
    }
    return text;
}

// Compares the tool's cut with clang's rows, in both directions. Returns the number of differences, which it names.
static size_t cuts_agree(const Names* names, const Cuts* cuts, const Rows* rows, const Pairs* tops, const char* tree)
{
    size_t wrong = 0u;
    for (size_t r = 0u; r < rows->count; r += 1u)
    {
        const Row* const row = &rows->items[r];
        bool found = false;
        for (size_t c = 0u; c < cuts->count; c += 1u)
        {
            const Code* const code = &cuts->items[c];
            for (size_t p = 0u; slice_compare(code->path, row->file) == 0 && p < code->piece_count; p += 1u)
            {
                const bool is = piece_is(code, &code->pieces[p], row);
                cuts->seen[c][p] = cuts->seen[c][p] || is;
                found = found || is;
            }
        }
        const Row* const before = r != 0u ? &rows->items[r - 1u] : row;
        const bool again = r != 0u && before->line == row->line && slice_compare(before->name, row->name) == 0 && slice_compare(before->file, row->file) == 0;
        if (!found)
        {
            fprintf(stderr, "%s", again ? "" : formatted("restructure: %s: clang has the %s %.*s at %.*s:%zu, and the cut doesn't\n", tree, gives_names[row->gives], (int)row->name.length, row->name.bytes, (int)row->file.length,
                                                         row->file.bytes, row->first));
            wrong += again ? 0u : 1u;
        }
    }
    for (size_t c = 0u; c < cuts->count; c += 1u)
    {
        const Code* const code = &cuts->items[c];
        for (size_t p = 0u; p < code->piece_count; p += 1u)
        {
            const Piece* const piece = &code->pieces[p];
            bool seen = cuts->seen[c][p] || piece->gives == GIVES_OTHER || slice_starts(code_of(code, piece->first), slice_of("#undef"));
            for (size_t k = 0u; !seen && k < cuts->count; k += 1u)
            {
                // Another value of a condition can have the same piece.
                const Code* const other = &cuts->items[k];
                for (size_t q = 0u; k != c && !seen && slice_compare(other->path, code->path) == 0 && q < other->piece_count; q += 1u)
                {
                    seen = cuts->seen[k][q] && other->lines[other->pieces[q].last].number == code->lines[piece->last].number && slice_compare(other->pieces[q].name, piece->name) == 0;
                }
            }
            const bool excused = seen || top_defines(tops, piece->name, code->path) || has_rule(names, NAME_UNSEEN, piece->name) || has_rule(names, NAME_GONE, piece->name);
            if (!excused)
            {
                fprintf(stderr, "restructure: %s: no build has the %s %.*s at %.*s:%zu. A line `unseen` can say why\n", tree, gives_names[piece->gives], (int)piece->name.length, piece->name.bytes, (int)code->path.length,
                        code->path.bytes, code->lines[piece->first].number);
                wrong += 1u;
            }
        }
    }
    return wrong;
}

// A definition as a sorted list has it: what it gives and its name, and its text, byte for byte. Of the tree before the move that is the text which the
// move writes.
static void piece_list(const Names* names, const Cuts* cuts, size_t first, size_t end, Pairs* list)
{
    for (size_t c = first; c < end; c += 1u)
    {
        const Code* const code = &cuts->items[c];
        const Section* const section = cuts->is_old ? section_of(names, code->path) : NULL;
        for (size_t p = 0u; p < code->piece_count; p += 1u)
        {
            const Piece* const piece = &code->pieces[p];
            if (gives_definition(piece->gives) || piece->gives == GIVES_ASSERTION)
            {
                const Place place = section != NULL ? place_of(names, section, piece->name) : (Place){ 0 };
                const Text text = piece_text(code, piece, piece_is_bare(&place, piece), NULL);
                pairs_add(list, slice_of(formatted("%.*s %s", (int)piece->name.length, piece->name.bytes, gives_names[piece->gives])), (Slice){ text.bytes, text.length });
            }
        }
    }
    pairs_sort(list);
}

static void pairs_sort_whole(Pairs* pairs)
{
    if (pairs->count != 0u)
    {
        qsort(pairs->items, pairs->count, sizeof(Pair), pair_whole_order);
    }
}

// Compares two lists of definitions. `where` says what the lists are about, and `shown` has what the new one may have besides. Returns the number of
// differences, which it names.
static size_t lists_differ(const Names* names, const Pairs* old, const Pairs* new, const Pairs* tops, const Pairs* shown, bool places, const char* where, const char* what)
{
    size_t wrong = 0u;
    size_t i = 0u;
    size_t k = 0u;
    while (i < old->count || k < new->count)
    {
        const int order = i == old->count ? 1 : k == new->count ? -1 : pair_whole_order(&old->items[i], &new->items[k]);
        const Slice key = order <= 0 ? old->items[i].old : new->items[k].old;
        const char* const space = memrchr(key.bytes, ' ', key.length);
        const Slice name = slice_first(key, (size_t)(space - key.bytes));
        const bool excused = has_rule(names, NAME_HAND, name) || has_rule(names, NAME_GONE, name) || (order > 0 && ((places ? top_defines(tops, name, new->items[k].new) : pairs_find(tops, name) != NULL) || pairs_find(shown, key) != NULL));
        if (order != 0 && !excused)
        {
            fprintf(stderr, "restructure: %s: %s %.*s: %s\n", where, what, (int)key.length, key.bytes, order < 0 ? "the old tree has it, and the new one doesn't" : "the new tree has it, and the old one doesn't");
            wrong += 1u;
        }
        i += order <= 0 ? 1u : 0u;
        k += order >= 0 ? 1u : 0u;
    }
    return wrong;
}

// Whether each object that a unit only declares has one owner among the units of its program.
static size_t owners_missing(const Names* names, const Rows* rows, const Pairs* all_units, size_t* shared)
{
    size_t wrong = 0u;
    Pairs asked = { 0 };
    for (size_t r = 0u; r < rows->count; r += 1u)
    {
        const Row* const row = &rows->items[r];
        const Slice units = units_of(row->unit);
        if (units.length != 0u && row->external && row->gives == GIVES_EXTERN && !has_rule(names, NAME_OUTSIDE, row->name))
        {
            pairs_add(&asked, slice_of(formatted("%.*s %.*s", (int)units.length, units.bytes, (int)row->name.length, row->name.bytes)), row->name);
        }
    }
    pairs_sort(&asked);
    for (size_t a = 0u; a < asked.count; a += 1u)
    {
        if (a == 0u || pair_order(&asked.items[a - 1u], &asked.items[a]) != 0)
        {
            const Slice units = slice_first(asked.items[a].old, asked.items[a].old.length - asked.items[a].new.length - 1u);
            size_t owners = 0u;
            for (size_t b = 0u; b < all_units->count; b += 1u)
            {
                bool owns = false;
                for (size_t r = 0u; slice_compare(units_of(all_units->items[b].old), units) == 0 && r < rows->count; r += 1u)
                {
                    const Row* const row = &rows->items[r];
                    owns = owns || ((row->gives == GIVES_INITIALIZED || row->gives == GIVES_TENTATIVE) && row->external && slice_compare(row->name, asked.items[a].new) == 0 && slice_compare(row->unit, all_units->items[b].old) == 0);
                }
                owners += owns ? 1u : 0u;
            }
            if (owners != 1u)
            {
                fprintf(stderr, "restructure: %.*s: %zu of its units define %.*s, and it has to be one\n", (int)units.length, units.bytes, owners, (int)asked.items[a].new.length, asked.items[a].new.bytes);
                wrong += 1u;
            }
            *shared += 1u;
        }
    }
    return wrong;
}

// The lines `without` that name something which the program never had.
static size_t given_up_missing(const Names* names, const Rows* rows)
{
    size_t wrong = 0u;
    for (size_t s = 0u; s < names->section_count; s += 1u)
    {
        const Section* const section = &names->sections[s];
        for (size_t i = 0u; i < section->rule_count; i += 1u)
        {
            const NameRule* const rule = &section->rules[i];
            bool had = rule->kind != NAME_WITHOUT;
            for (size_t r = 0u; !had && r < rows->count; r += 1u)
            {
                const Row* const row = &rows->items[r];
                const bool defines = gives_definition(row->gives) || row->gives == GIVES_ASSERTION;
                had = defines && slice_compare(row->file, section->file) == 0 && slice_compare(row->name, rule->file) == 0 && fits(rule->pattern, row->build);
            }
            if (!had)
            {
                fprintf(stderr, "restructure: %.*s never had %.*s of %.*s, which a line `without` names\n", (int)rule->pattern.length, rule->pattern.bytes, (int)rule->file.length, rule->file.bytes, (int)section->file.length,
                        section->file.bytes);
                wrong += 1u;
            }
        }
    }
    return wrong;
}

// Compares clang's lists of the tree before the move and after it. Returns whether every definition is there again, once, where it belongs.
static bool account(const Names* names, const char* old_root, const char* old_list, const char* new_root, const char* new_list)
{
    Pairs old_files = { 0 };
    Pairs new_files = { 0 };
    for (size_t i = 0u; i < names->section_count; i += 1u)
    {
        pairs_add(&old_files, names->sections[i].file, names->sections[i].file);
    }
    for (size_t i = 0u; i < names->top_count; i += 1u)
    {
        pairs_add(&new_files, names->tops[i].file, names->tops[i].file);
    }
    pairs_sort(&old_files);
    pairs_sort(&new_files);
    Pairs builds = { 0 };
    Pairs new_builds = { 0 };
    Pairs old_units = { 0 };
    Pairs new_units = { 0 };
    const Rows old_rows = rows_read(old_list, &old_files, &names->programs, &builds, &old_units);
    const Rows new_rows = rows_read(new_list, &new_files, &names->programs, &new_builds, &new_units);
    size_t wrong = 0u;
    for (size_t i = 0u; i < builds.count || i < new_builds.count; i += 1u)
    {
        if (i >= builds.count || i >= new_builds.count || pair_order(&builds.items[i], &new_builds.items[i]) != 0)
        {
            die("the two lists aren't about the same builds");
        }
    }
    // The old files, first as the move decides their conditions, then for each other value.
    Cuts old_cuts = { .is_old = true };
    Cuts new_cuts = { 0 };
    Pairs dropped = { 0 };
    for (size_t i = 0u; i < names->section_count; i += 1u)
    {
        const Text text = tree_text(old_root, names->sections[i].file);
        cuts_add(&old_cuts, code_read(names->sections[i].file, (Slice){ text.bytes, text.length }, &names->sections[i].values, &names->sections[i].meanings, &dropped));
    }
    const size_t decided = old_cuts.count;
    for (size_t i = 0u; i < names->section_count; i += 1u)
    {
        const Values* const values = &names->sections[i].values;
        size_t asked = 0u;
        for (size_t v = 0u; v < values->count; v += 1u)
        {
            asked = values->items[v].is_asked ? v : asked;
            const Text text = tree_text(old_root, names->sections[i].file);
            Value* const items = calloc(values->count, sizeof(Value));
            if (items == NULL)
            {
                die("out of memory");
            }
            memcpy(items, values->items, values->count * sizeof(Value));
            // The first turn of each macro is about its not being there at all.
            items[asked].is_defined = v != asked;
            items[asked].number = values->items[v].number;
            const Values other = { .items = items, .count = values->count };
            cuts_add(&old_cuts, code_read(names->sections[i].file, (Slice){ text.bytes, text.length }, &other, &names->sections[i].meanings, &dropped));
        }
    }
    // A macro that means `inline` can stand in any of the new files.
    Meanings meanings = { 0 };
    for (size_t i = 0u; i < names->section_count; i += 1u)
    {
        const Pairs* const inlines = &names->sections[i].meanings.inlines;
        for (size_t k = 0u; k < inlines->count; k += 1u)
        {
            pairs_add(&meanings.inlines, inlines->items[k].old, inlines->items[k].new);
        }
    }
    pairs_sort(&meanings.inlines);
    for (size_t i = 0u; i < names->top_count; i += 1u)
    {
        const Text text = tree_text(new_root, names->tops[i].file);
        const Values none = { 0 };
        cuts_add(&new_cuts, code_read(names->tops[i].file, (Slice){ text.bytes, text.length }, &none, &meanings, &dropped));
    }
    for (size_t i = 0u; i < old_cuts.count + new_cuts.count; i += 1u)
    {
        const Code* const code = i < old_cuts.count ? &old_cuts.items[i] : &new_cuts.items[i - old_cuts.count];
        fprintf(stderr, "%s", code->problems.length != 0u ? code->problems.bytes : "");
        wrong += code->problems.length != 0u ? 1u : 0u;
    }
    const Pairs tops = tops_define(names);
    wrong += cuts_agree(names, &old_cuts, &old_rows, &(Pairs){ 0 }, "before") + cuts_agree(names, &new_cuts, &new_rows, &tops, "after");
    // The text of each definition, whichever build has it.
    Pairs old_texts = { 0 };
    Pairs new_texts = { 0 };
    piece_list(names, &old_cuts, 0u, decided, &old_texts);
    piece_list(names, &new_cuts, 0u, new_cuts.count, &new_texts);
    pairs_sort_whole(&old_texts);
    pairs_sort_whole(&new_texts);
    wrong += lists_differ(names, &old_texts, &new_texts, &tops, &(Pairs){ 0 }, false, "text", "the text of");
    // Each build's definitions, and where they are now.
    size_t count = 0u;
    size_t given_count = 0u;
    for (size_t b = 0u; b < builds.count; b += 1u)
    {
        const Slice build = builds.items[b].old;
        Pairs old_items = { 0 };
        Pairs new_items = { 0 };
        // Where two files have become one, a program that had one of them now sees the other's too.
        Pairs had = { 0 };
        Pairs shown = { 0 };
        for (size_t r = 0u; r < old_rows.count; r += 1u)
        {
            if (slice_compare(old_rows.items[r].build, build) == 0)
            {
                pairs_add(&had, old_rows.items[r].file, old_rows.items[r].file);
            }
        }
        pairs_sort(&had);
        for (size_t r = 0u; r < old_rows.count; r += 1u)
        {
            const Row* const row = &old_rows.items[r];
            if (pairs_find(&had, row->file) == NULL)
            {
                pairs_add(&shown, slice_of(formatted("%.*s %s", (int)row->name.length, row->name.bytes, gives_names[row->gives])), row->file);
            }
        }
        pairs_sort(&shown);
        for (size_t r = 0u; r < old_rows.count + new_rows.count; r += 1u)
        {
            const bool is_old = r < old_rows.count;
            const Row* const row = is_old ? &old_rows.items[r] : &new_rows.items[r - old_rows.count];
            const bool defines = gives_definition(row->gives) || row->gives == GIVES_ASSERTION;
            if (defines && slice_compare(row->build, build) == 0)
            {
                Slice file = row->file;
                Slice name = row->name;
                const Section* const section = is_old ? section_of(names, row->file) : NULL;
                const bool given_up = section != NULL && is_given_up(section, build, row->name);
                const Code* code = NULL;
                const Piece* const piece = is_old || row->gives == GIVES_ASSERTION ? cuts_piece(is_old ? &old_cuts : &new_cuts, row, &code) : NULL;
                if (section != NULL)
                {
                    // The list says what a macro in front of a definition means. For clang that can be `inline` in one unit and something else in another.
                    const Place place = place_of(names, section, row->name);
                    file = place_for(&place, row->gives, piece != NULL ? piece->is_inline : row->is_inline);
                }
                if (row->gives == GIVES_ASSERTION)
                {
                    // It has no name. clang's list says which definition stands before it, and that can be another one after the move. It holds in any file.
                    file = (Slice){ 0 };
                    name = piece != NULL ? code_of(code, piece->first) : row->name;
                }
                if (!given_up)
                {
                    pairs_add(is_old ? &old_items : &new_items, slice_of(formatted("%.*s %s", (int)name.length, name.bytes, gives_names[row->gives])), file);
                }
                given_count += given_up ? 1u : 0u;
            }
        }
        pairs_sort_whole(&old_items);
        pairs_sort_whole(&new_items);
        if (pairs_find(&names->programs, build) != NULL)
        {
            pairs_unique(&old_items);
            pairs_unique(&new_items);
        }
        wrong += lists_differ(names, &old_items, &new_items, &tops, &shown, true, slice_text(build), "in its place,");
        count += old_items.count;
    }
    wrong += given_up_missing(names, &old_rows);
    size_t shared = 0u;
    wrong += owners_missing(names, &new_rows, &new_units, &shared);
    if (builds.count == 0u || count == 0u)
    {
        die("the lists have no definition of the files that move");
    }
    printf("restructure: %zu definitions in %zu builds, %zu texts, %zu objects that units share, %zu more that programs have given up: %zu differences\n", count, builds.count, old_texts.count, shared, given_count, wrong);
    return wrong == 0u;
}

// ---------------------------------------------------------------------------
// merge
// ---------------------------------------------------------------------------

#define BUSTER_RESTRUCTURE_MAP "src/buster/tools/ci/restructure.map"

// The moves that a merge makes on both sides: those that its target has, and the commit that the branch started from doesn't.
typedef struct Moves Moves;
struct Moves
{
    const Map* map;                                // or NULL
    const Names* names[BUSTER_RESTRUCTURE_LISTS]; // or NULL each
};

// A commit with the files and definitions of `commit` where the moves put them.
static char* moved_commit(const char* root, const Moves* moves, const char* commit, const char* parent, Left* left, Learned learned[static BUSTER_RESTRUCTURE_LISTS])
{
    char* directory = formatted("%s/restructure-XXXXXX", getenv("TMPDIR") != NULL ? getenv("TMPDIR") : "/tmp");
    if (mkdtemp(directory) == NULL)
    {
        die("can't make %s", directory);
    }
    git(root, "worktree", "add", "--quiet", "--detach", directory, (char*)commit);
    if (moves->map != NULL)
    {
        (void)apply(directory, moves->map, left);
    }
    size_t wrong = 0u;
    for (size_t i = 0u; wrong == 0u && i < BUSTER_RESTRUCTURE_LISTS; i += 1u)
    {
        wrong = moves->names[i] != NULL ? apply_names(directory, moves->names[i], restructure_lists[i], &learned[i]) : 0u;
    }
    char* tree = wrong == 0u ? git(directory, "write-tree") : NULL;
    git(root, "worktree", "remove", "--force", directory);
    if (wrong != 0u)
    {
        die("%zu problems, so nothing was changed", wrong);
    }
    return git(root, "commit-tree", tree, "-p", (char*)parent, "-m", formatted("%s with its files moved", commit));
}

// Puts the result of git's merge into the index and the working tree, as `git merge` leaves it: the files, the stages of
// those with a conflict, and what the commit needs to know.
static void merge_place(const char* root, Slice result, const char* target)
{
    // The tree, then the stages of the files with a conflict, then an empty part and the messages, all with a zero byte behind.
    const Slice tree = slice_of(result.bytes);
    // Git refuses to replace a file that it doesn't know, but not one that it ignores. Here neither is lost.
    Text added;
    if (git_status(root, &added, "diff", "--no-renames", "--diff-filter=A", "--name-only", "-z", "HEAD", slice_text(tree)) != 0)
    {
        die("git diff failed");
    }
    size_t wrong = 0u;
    for (size_t at = 0u; at < added.length;)
    {
        const Slice path = slice_of(added.bytes + at);
        wrong += place_is_free(root, path, path) ? 0u : 1u;
        at += path.length + 1u;
    }
    if (wrong != 0u)
    {
        die("%zu files are in the way, so nothing was changed", wrong);
    }
    git(root, "read-tree", "-m", "-u", "HEAD", slice_text(tree));
    Text stages = { 0 };
    Slice last = { 0 };
    size_t at = tree.length + 1u;
    for (Slice entry = at < result.length ? slice_of(result.bytes + at) : (Slice){ 0 }; entry.length != 0u; entry = at < result.length ? slice_of(result.bytes + at) : (Slice){ 0 })
    {
        const char* tab = memchr(entry.bytes, '\t', entry.length);
        const Slice path = tab != NULL ? slice_from(entry, (size_t)(tab - entry.bytes) + 1u) : entry;
        if (slice_compare(path, last) != 0)
        {
            // Mode 0 takes the file with its markers out of the index.
            char* gone = formatted("0 0000000000000000000000000000000000000000\t%.*s", (int)path.length, path.bytes);
            pathspec_add(&stages, slice_of(gone));
            fprintf(stderr, "restructure: a conflict in %.*s\n", (int)path.length, path.bytes);
            last = path;
        }
        pathspec_add(&stages, entry);
        at += entry.length + 1u;
    }
    if (stages.length != 0u)
    {
        git_checked(root, (Slice){ stages.bytes, stages.length }, (char*[]){ "update-index", "-z", "--index-info", NULL });
    }
    const char* head = git(root, "rev-parse", "--path-format=absolute", "--git-path", "MERGE_HEAD");
    const char* message = git(root, "rev-parse", "--path-format=absolute", "--git-path", "MERGE_MSG");
    file_write(head, slice_of(formatted("%s\n", git(root, "rev-parse", formatted("%s^{commit}", target)))), 0644);
    file_write(message, slice_of(formatted("Merge %s, with what this branch has at its new places\n", target)), 0644);
}

// A commit's list of names at PATH, if it has it and it is in force.
static bool names_at(const char* root, const char* commit, const char* path, const Pairs* places, Names* names)
{
    Text text = { 0 };
    const bool there = git(root, "ls-tree", "--name-only", (char*)commit, (char*)path)[0] != 0 && git_status(root, &text, "show", formatted("%s:%s", commit, path)) == 0;
    *names = there ? names_read((Slice){ text.bytes, text.length }, path) : (Names){ 0 };
    names->places = *places;
    return there && !names->staged;
}

// The commit that HEAD and `target` have both started from. If each has merged a third branch, or one of them the other's from before, there are several,
// none of them in another one. Then it is a merge of them all, as `git merge` makes one for itself: with one of them alone, what both sides have from the
// others would look like a change of each, and conflict where one of them has gone on from it.
static char* merge_start(const char* root, const char* target)
{
    char* const all = git(root, "merge-base", "--all", "HEAD", (char*)target);
    char* result = NULL;
    size_t count = 0u;
    for (char* next = all; next != NULL && next[0] != 0; count += 1u)
    {
        char* const end = strchr(next, '\n');
        if (end != NULL)
        {
            *end = 0;
        }
        if (result == NULL)
        {
            result = next;
        }
        else
        {
            // With a conflict among them the tree has git's markers in it, and stays the start all the same.
            Text tree;
            const int status = git_status(root, &tree, "merge-tree", "--write-tree", "-z", "--no-messages", result, next);
            if (status > 1)
            {
                die("git merge-tree failed (exit %d)", status);
            }
            result = git(root, "commit-tree", slice_text(slice_of(tree.bytes)), "-p", result, "-p", next, "-m", "What two branches have started from");
        }
        next = end != NULL ? end + 1 : NULL;
    }
    if (result == NULL)
    {
        die("this branch and %s have no commit in common", target);
    }
    if (count > 1u)
    {
        printf("restructure: the branch has started from %zu commits, which are merged for that\n", count);
    }
    return result;
}

// Returns whether the merge has no conflict and is committed. `named` gets the number of mentions that the branch's author has to look at.
static bool merge(const char* root, const char* target, const Pairs* places, size_t* named)
{
    if (git(root, "status", "--porcelain", "--untracked-files=no")[0] != 0)
    {
        die("commit your changes first");
    }
    Text map_text;
    if (git_status(root, &map_text, "show", formatted("%s:%s", target, BUSTER_RESTRUCTURE_MAP)) != 0)
    {
        die("%s has no %s: nothing has moved there", target, BUSTER_RESTRUCTURE_MAP);
    }
    const Map map = map_read((Slice){ map_text.bytes, map_text.length }, BUSTER_RESTRUCTURE_MAP);
    char* base = merge_start(root, target);
    Names names[BUSTER_RESTRUCTURE_LISTS];
    Moves moves = { 0 };
    moves.map = git(root, "ls-tree", "--name-only", base, BUSTER_RESTRUCTURE_MAP)[0] == 0 ? &map : NULL;
    bool any = moves.map != NULL;
    for (size_t i = 0u; i < BUSTER_RESTRUCTURE_LISTS; i += 1u)
    {
        Names old_names;
        moves.names[i] = names_at(root, target, restructure_lists[i], places, &names[i]) && !names_at(root, base, restructure_lists[i], places, &old_names) ? &names[i] : NULL;
        any = any || moves.names[i] != NULL;
    }
    if (!any)
    {
        die("this branch has every move of %s already: use git merge", target);
    }
    printf("restructure: moving what is in the commit that the branch started from, %.12s\n", base);
    Left left = { .learns = true };
    Learned learned[BUSTER_RESTRUCTURE_LISTS] = { 0 };
    for (size_t i = 0u; i < BUSTER_RESTRUCTURE_LISTS; i += 1u)
    {
        learned[i].learns = true;
    }
    char* moved_base = moved_commit(root, &moves, base, base, &left, learned);
    left.learns = false;
    for (size_t i = 0u; i < BUSTER_RESTRUCTURE_LISTS; i += 1u)
    {
        learned[i].learns = false;
        learned[i].compares = true;
    }
    printf("restructure: moving what is in the branch\n");
    char* moved_head = moved_commit(root, &moves, git(root, "rev-parse", "HEAD"), moved_base, &left, learned);
    *named = left.count;
    Text result;
    const int status = git_status(root, &result, "merge-tree", "--write-tree", "-z", "--messages", formatted("--merge-base=%s", moved_base), moved_head, (char*)target);
    if (status > 1)
    {
        die("git merge-tree failed (exit %d)", status);
    }
    merge_place(root, (Slice){ result.bytes, result.length }, target);
    if (status == 0)
    {
        git(root, "commit", "--quiet", "--no-edit");
        printf("restructure: merged %s\n", target);
    }
    else
    {
        printf("restructure: resolve the conflicts, `git add` the files and `git commit`, or `git merge --abort`\n");
    }
    return status == 0;
}

// ---------------------------------------------------------------------------
// The self-test
// ---------------------------------------------------------------------------

typedef struct Sample Sample;
struct Sample
{
    const char* path;
    const char* text;
};

static const char test_map[] =
    "# A comment\n\n"
    "file src/buster/compiler/foreign.c src/buster/linker/resolve.c\n"
    "file src/buster/compiler/foreign_*_test.c src/tests/linker/*.c\n"
    "file src/buster/compiler/foreign_*.c src/buster/linker/*.c\n"
    "file src/buster/compiler/lane.c src/buster/lane.c\n"
    "file src/buster/compiler/x_same.c src/buster/one/both.c\n"
    "file tools/wavefront/wf_cc.c src/buster/app/cc.c\n"
    "file tools/wavefront/* ?\n"
    "file tools/ci/* src/buster/tools/ci/*\n"
    "file tools/performance/* src/buster/tools/dev/performance/*\n"
    "file tests/wavefront/* src/samples/compiler/*\n"
    "file tests/foreign/*.c src/tests/linker/*.c\n"
    "file tests/foreign/* src/samples/linker/*\n"
    "dir tools/ci src/buster/tools/ci\n"
    "dir tests/wavefront src/samples/compiler\n"
    "word buster-wf-cc buster-cc\n"
    "keep docs/old.md\n"
    "edit src/samples/compiler/values/one.c\n"
    "keep src/buster/tools/ci/restructure.map\n";

static const Sample test_before[] = {
    { "src/buster/compiler/foreign.c",
      "// foreign.c resolves. See foreign_gc.c, lane.c and docs/a.md.\n#include <buster/compiler/lane.c>\n#include \"foreign_gc.c\"\n#include <stdio.h>\n\nint a; // foreign_gc.c\n" },
    { "src/buster/compiler/foreign_gc.c", "#include \"lane.c\"\n" },
    { "src/buster/compiler/foreign_gc_test.c", "#include <buster/compiler/foreign.c>\n#include \"foreign_gc.c\"\n" },
    { "src/buster/compiler/foreign_say_test.c", "#include \"lane.c\"\nconst char* probe = \"#include <buster/compiler/foreign.c>\\n\";\n" },
    { "src/buster/compiler/lane.c", "int lane;\n" },
    { "src/buster/compiler/lex.c", "// Stays, beside foreign.c.\n" },
    { "tools/ci/a.c", "#include \"../performance/core.c\"\n#include \"b.h\"\nconst char* path = \"%s/tools/ci/b.h\";\nconst char* directory = \"tools/ci\";\nputs(\"\\ntools/ci/b.h\\tbuster-wf-cc\\n\");\nprintf(\"%.*sbuster-wf-cc %sb.h\", 1, a, b);\n" },
    { "tools/ci/b.h", "// tools/ci/a.c\n" },
    { "tools/ci/usage.c",
      "//   cc -std=c17 -O2 -Wall -Wextra -Werror -Wpedantic -Wshadow -Wconversion -o build/usage tools/ci/usage.c && ./usage\n//   ./usage --all # everything\n"
      "//\n//   usage FILE          reads FILE, as tools/ci/a.c does, and says what is in it, what isn't, and what should be there\n//   usage DIR           each one\n"
      "//\n// These words are as many as fit in a line, and one of them is tools/ci/a.c, which grows, so that the last word goes to\n// clang and all the others of the next line.\n" },
    { "tools/performance/core.c", "int core;\n" },
    { "tools/wavefront/wf_cc.c", "#include <buster/compiler/lex.c>\nconst char* tool = \"buster-wf-cc\";\n" },
    { "tests/wavefront/values/one.c", "// tools/ci/a.c reads this. foreign.c is a name of its own, and buster-wf-cc a program's.\n" },
    { "tests/foreign/client.c", "int client;\n" },
    { "tests/foreign/icf/consumer.c", "int consumer;\n" },
    { "tests/foreign/icf/exports.s", "exports:\n" },
    { "tests/wavefront/values/literal.c", "const char* const said[] = { \"buster-wf-cc\", \"tools/ci/a.c\" }; // tools/ci/a.c\n" },
    { "tests/wavefront/values/literal.expected", "tools/ci/a.c:1:1: error: buster-wf-cc\n" },
    { "run.sh", "clang \"$root/tools/ci/a.c\" -o build/buster-wf-cc-san && buster-wf-ccx tests/wavefront/values/one.c tests/single-exec/one.c && ls x.dir/tools/ci/a.c.o\n" },
    { "docs/old.md", "foreign.c and tools/ci/a.c were names of buster-wf-cc's.\n" },
    { "docs/a.md",
      "See [foreign.c](../src/buster/compiler/foreign.c) and [then](https://github.com/buster14a/buster/blob/0123456789abcdef0123456789abcdef01234567/src/buster/compiler/foreign.c),\n"
      "[now](https://github.com/buster14a/buster/blob/main/tools/ci/a.c), [there](https://github.com/buster14a/buster-performance/blob/main/tools/ci/a.c), `tools/wavefront/` and `foreign_gc.c`.\n"
      "\n"
      "- An item that has the name foreign.c and is long enough that its last words don't fit when the name has become more,\n"
      "  and goes on\n"
      "- Another one, foreign.c: one two three four five six seven eight nine ten eleven twelve thirteen and all below 15. More\n"
      "\n"
      "A paragraph with foreign.c, foreign.c and foreign.c, whose second line goes on where the first one is full and so on. And\n"
      "here is its end.\n"
      "Layout: a line that begins itself, with foreign.c, foreign.c, foreign.c, foreign.c, foreign.c, foreign.c and foreign.c.\n"
      "Then: another one.\n"
      "\n"
      "| foreign.c | A row of a table stays one line, however long it is, because a break would end it, and so it is with this one here |\n" },
};

static const Sample test_after[] = {
    { "src/buster/linker/resolve.c",
      "// linker/resolve.c resolves. See linker/gc.c, lane.c and docs/a.md.\n#include <buster/lane.c>\n#include \"gc.c\"\n#include <stdio.h>\n\nint a; // linker/gc.c\n" },
    { "src/buster/linker/gc.c", "#include \"../lane.c\"\n" },
    { "src/tests/linker/gc.c", "#include <buster/linker/resolve.c>\n#include <buster/linker/gc.c>\n" },
    { "src/tests/linker/say.c", "#include \"../../buster/lane.c\"\nconst char* probe = \"#include <buster/linker/resolve.c>\\n\";\n" },
    { "src/buster/lane.c", "int lane;\n" },
    { "src/buster/compiler/lex.c", "// Stays, beside linker/resolve.c.\n" },
    { "src/buster/tools/ci/a.c",
      "#include \"../dev/performance/core.c\"\n#include \"b.h\"\nconst char* path = \"%s/src/buster/tools/ci/b.h\";\nconst char* directory = \"src/buster/tools/ci\";\nputs(\"\\nsrc/buster/tools/ci/b.h\\tbuster-cc\\n\");\nprintf(\"%.*sbuster-cc %sb.h\", 1, a, b);\n" },
    { "src/buster/tools/ci/b.h", "// src/buster/tools/ci/a.c\n" },
    { "src/buster/tools/ci/usage.c",
      "//   cc -std=c17 -O2 -Wall -Wextra -Werror -Wpedantic -Wshadow -Wconversion -o build/usage src/buster/tools/ci/usage.c && ./usage\n//   ./usage --all # everything\n"
      "//\n//   usage FILE          reads FILE, as src/buster/tools/ci/a.c does, and says what is in it, what isn't, and what should be there\n//   usage DIR           each one\n"
      "//\n// These words are as many as fit in a line, and one of them is src/buster/tools/ci/a.c, which grows, so that the last\n// word goes to clang and all the others of the next line.\n" },
    { "src/buster/tools/dev/performance/core.c", "int core;\n" },
    { "src/buster/app/cc.c", "#include <buster/compiler/lex.c>\nconst char* tool = \"buster-cc\";\n" },
    { "src/samples/compiler/values/one.c", "// src/buster/tools/ci/a.c reads this. foreign.c is a name of its own, and buster-cc a program's.\n" },
    { "src/tests/linker/client.c", "int client;\n" },
    { "src/samples/linker/icf/consumer.c", "int consumer;\n" },
    { "src/samples/linker/icf/exports.s", "exports:\n" },
    { "src/samples/compiler/values/literal.c", "const char* const said[] = { \"buster-wf-cc\", \"tools/ci/a.c\" }; // tools/ci/a.c\n" },
    { "src/samples/compiler/values/literal.expected", "tools/ci/a.c:1:1: error: buster-wf-cc\n" },
    { "run.sh", "clang \"$root/src/buster/tools/ci/a.c\" -o build/buster-cc-san && buster-wf-ccx src/samples/compiler/values/one.c tests/single-exec/one.c && ls x.dir/src/buster/tools/ci/a.c.o\n" },
    { "docs/old.md", "foreign.c and tools/ci/a.c were names of buster-wf-cc's.\n" },
    { "docs/a.md",
      "See [linker/resolve.c](../src/buster/linker/resolve.c) and\n"
      "[then](https://github.com/buster14a/buster/blob/0123456789abcdef0123456789abcdef01234567/src/buster/compiler/foreign.c),\n"
      "[now](https://github.com/buster14a/buster/blob/main/src/buster/tools/ci/a.c),\n"
      "[there](https://github.com/buster14a/buster-performance/blob/main/tools/ci/a.c), `tools/wavefront/` and `linker/gc.c`.\n"
      "\n"
      "- An item that has the name linker/resolve.c and is long enough that its last words don't fit when the name has become\n"
      "  more, and goes on\n"
      "- Another one, linker/resolve.c: one two three four five six seven eight nine ten eleven twelve thirteen and all\n"
      "  below 15. More\n"
      "\n"
      "A paragraph with linker/resolve.c, linker/resolve.c and linker/resolve.c, whose second line goes on where the first one\n"
      "is full and so on. And here is its end.\n"
      "Layout: a line that begins itself, with linker/resolve.c, linker/resolve.c, linker/resolve.c, linker/resolve.c,\n"
      "linker/resolve.c, linker/resolve.c and linker/resolve.c. Then: another one.\n"
      "\n"
      "| linker/resolve.c | A row of a table stays one line, however long it is, because a break would end it, and so it is with this one here |\n" },
};

static void test_write(const char* root, const Sample* samples, size_t count)
{
    for (size_t i = 0u; i < count; i += 1u)
    {
        file_write(formatted("%s/%s", root, samples[i].path), slice_of(samples[i].text), 0644);
    }
}

// freopen for a child of the test, whose output isn't read where this fails. gcc takes no cast to void for its result.
static bool test_redirect(const char* path, const char* mode, FILE* stream)
{
    return freopen(path, mode, stream) != NULL;
}

static bool test_expect(bool good, const char* what)
{
    if (!good)
    {
        fprintf(stderr, "restructure --self-test FAIL: %s\n", what);
    }
    return good;
}

static bool test_same(const char* root, const Sample* samples, size_t count)
{
    bool same = true;
    for (size_t i = 0u; i < count; i += 1u)
    {
        Text text;
        const bool read = file_read(formatted("%s/%s", root, samples[i].path), &text);
        const bool right = read && strcmp(text.bytes, samples[i].text) == 0;
        if (!right)
        {
            fprintf(stderr, "restructure --self-test FAIL: %s is\n%s\nand should be\n%s\n", samples[i].path, read ? text.bytes : "(missing)", samples[i].text);
        }
        same = same && right;
    }
    return same;
}

static void test_commit(const char* root, const char* message)
{
    git(root, "add", "--all");
    git(root, "commit", "--quiet", "-m", (char*)message);
}

// What a repository has, in the index and on the disk, whether Git knows it or not, and what is in the directory beside it.
static char* test_state(const char* root)
{
    Text state = { 0 };
    char* const listed[] = { git(root, "ls-files", "--stage"), git(root, "status", "--porcelain", "--untracked-files=all", "--ignored") };
    char* const command = formatted("cd '%s' && find . \"../$(basename \"$PWD\").out\" -path ./.git -prune -o \\( -type f -o -type l \\) -print0 2> /dev/null | sort -z | "
                                    "xargs -0 sh -c 'for f; do printf \"%%s \" \"$f\"; readlink \"$f\" || cksum < \"$f\"; done' sh",
                                    root);
    FILE* const stream = popen(command, "r");
    char bytes[4096];
    for (size_t length = stream != NULL ? fread(bytes, 1u, sizeof(bytes), stream) : 0u; length != 0u; length = fread(bytes, 1u, sizeof(bytes), stream))
    {
        text_add(&state, bytes, length);
    }
    const bool read = stream != NULL && pclose(stream) == 0 && state.length != 0u;
    return read ? formatted("%s\n%s\n%.*s", listed[0], listed[1], (int)state.length, state.bytes) : formatted("not read");
}

// Something that would be lost: `apply`, or `merge` if there is a target, refuses and changes nothing, neither here nor in the directory beside it.
static bool test_refusals(const char* root, const char* target)
{
#define BUSTER_TEST_BESIDE "\"$PWD.out\""
    static const struct
    {
        const char* make;
        const char* what;
    } cases[] = {
        { "mkdir -p src/buster && echo mine > src/buster/lane.c", "an untracked file at a new place is lost" },
        { "mkdir -p src/buster && echo mine > src/buster/lane.c && echo /src/buster/lane.c > .git/info/exclude", "an ignored file at a new place is lost" },
        { "mkdir -p src/buster/lane.c && echo mine > src/buster/lane.c/mine && echo mine > .git/info/exclude", "an ignored directory at a new place isn't seen" },
        { "ln -s nowhere src/buster/lane.c && echo /src/buster/lane.c > .git/info/exclude", "an ignored link at a new place is lost" },
        { "echo mine > src/samples && echo /src/samples > .git/info/exclude", "an ignored file stands where a directory has to be, and is lost" },
        { "mkdir " BUSTER_TEST_BESIDE " && ln -s " BUSTER_TEST_BESIDE " src/samples && echo /src/samples > .git/info/exclude", "files go through a link out of the repository" },
        { "mv tools/ci " BUSTER_TEST_BESIDE " && ln -s " BUSTER_TEST_BESIDE " tools/ci", "files are taken out of another checkout" },
        { "mv docs " BUSTER_TEST_BESIDE " && ln -s " BUSTER_TEST_BESIDE " docs", "texts are changed in another checkout" },
        { "rm tools/ci/b.h", "a tracked file that isn't there is noticed too late" },
    };
    bool ok = true;
    for (size_t i = 0u; i < sizeof(cases) / sizeof(cases[0]); i += 1u)
    {
        bool good = system(formatted("cd '%s' && %s", root, cases[i].make)) == 0;
        const char* before = test_state(root);
        fflush(NULL);
        const pid_t child = fork();
        if (child == 0)
        {
            size_t named = 0u;
            const Map map = map_read(slice_of(test_map), "the test's map");
            (void)test_redirect("/dev/null", "w", stderr);
            (void)(target != NULL ? merge(root, target, &(Pairs){ 0 }, &named) : apply(root, &map, &(Left){ 0 }) != 0u);
            _exit(0);
        }
        int status = 0;
        good = good && child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 2 && strcmp(before, "not read") != 0 && strcmp(before, test_state(root)) == 0;
        ok = test_expect(good, formatted("%s: %s", target != NULL ? "merge" : "apply", cases[i].what)) && ok;
        ok = test_expect(system(formatted("cd '%s' && : > .git/info/exclude && rm -rf " BUSTER_TEST_BESIDE " && git clean -fdxq && git reset --quiet --hard && git clean -fdxq", root)) == 0, "the test can't clean up") && ok;
    }
    return ok;
}

// A disk that is full: at the first byte of a new text, and in the middle of it. The old one has changes that aren't committed, and stays whole.
static bool test_full_disk(const char* root)
{
    static const rlim_t limits[] = { 0u, 100u };
    bool ok = true;
    for (size_t i = 0u; i < sizeof(limits) / sizeof(limits[0]); i += 1u)
    {
        bool good = system(formatted("cd '%s' && echo 'My own words, not committed, about foreign.c.' >> docs/a.md", root)) == 0;
        const char* before = test_state(root);
        fflush(NULL);
        const pid_t child = fork();
        if (child == 0)
        {
            const Map map = map_read(slice_of(test_map), "the test's map");
            const struct rlimit limit = { limits[i], limits[i] };
            (void)test_redirect("/dev/null", "w", stderr);
            if (signal(SIGXFSZ, SIG_IGN) != SIG_ERR && setrlimit(RLIMIT_FSIZE, &limit) == 0)
            {
                (void)apply(root, &map, &(Left){ 0 });
            }
            _exit(0);
        }
        int status = 0;
        good = good && child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 2 && strcmp(before, "not read") != 0 && strcmp(before, test_state(root)) == 0;
        ok = test_expect(good, "a text is lost, or a part of the new one stays, when the disk is full") && ok;
        ok = test_expect(system(formatted("cd '%s' && git reset --quiet --hard && git clean -fdxq", root)) == 0, "the test can't clean up") && ok;
    }
    return ok;
}

// A text that changes is a file of its own afterwards, as after a checkout: a hard link to the old one keeps its bytes.
static bool test_hard_link(const char* root, bool after)
{
    return system(formatted(after ? "cd '%s' && cmp -s " BUSTER_TEST_BESIDE "/a.md " BUSTER_TEST_BESIDE "/copy && ! cmp -s docs/a.md " BUSTER_TEST_BESIDE "/copy && rm -r " BUSTER_TEST_BESIDE
                                  : "cd '%s' && mkdir " BUSTER_TEST_BESIDE " && ln docs/a.md " BUSTER_TEST_BESIDE "/a.md && cp docs/a.md " BUSTER_TEST_BESIDE "/copy",
                            root)) == 0;
}

// ---------------------------------------------------------------------------
// The self-test of the definitions
// ---------------------------------------------------------------------------

static const char test_names[] =
    "staged\n"
    "# A comment\n"
    "file src/buster/lane.c\n"
    "decide UNIT=0 UNIT_MAIN=0 UNIT_SIDE=1\n"
    "gone report\n"
    "declare BUSTER_PLACE\n"
    "include src/buster/unity.c\n"
    "unseen ARENA_STEP no build here is a fast one\n"
    "unseen lane_fast the same\n"
    "unseen arena_step the same\n"
    "outside lane_linked the linker makes it\n"
    "hand lane_count returns another number since\n"
    "to src/buster/arena.c arena_* Arena* ARENA_*\n"
    "in src/buster/arena.h Arena arena_take arena_size ARENA_BYTES arena_shared arena_limit arena_made arena_calls\n"
    "state src/buster/arena_state.c arena_shared\n"
    "to src/buster/lane.c *\n"
    "in src/buster/lane.h lane_count LaneKind lane_linked\n"
    "file src/buster/tools/core.c\n"
    "to src/buster/text.c text_*\n"
    "in src/buster/text.h text_length\n"
    "include src/buster/text.c\n"
    "file src/tests/old.c\n"
    "to src/tests/old_text.c *\n"
    "include src/tests/old_text.c\n"
    "new src/buster/arena.h\n| // Arenas.\n| #pragma once\n|\n| #include <stdint.h>\n"
    "new src/buster/arena.c\n| #include \"arena.h\"\n"
    "new src/buster/arena_state.c\n| #include \"arena.h\"\n"
    "new src/buster/lane.h\n| #pragma once\n| #include \"arena.h\"\n"
    "new src/buster/lane.c\n| #include \"lane.h\"\n| #define ARENA_TOP 1\n| typedef struct Arena Arena;\n"
    "new src/buster/text.h\n| #pragma once\n"
    "new src/buster/text.c\n| #include \"text.h\"\n"
    "new src/tests/old_text.c\n| // Its tests.\n";

#define BUSTER_TEST_LANE "src/buster/lane.c"

static const Sample names_before[] = {
    { BUSTER_TEST_LANE,
      "// The old file's own words.\n"
      "#include <stdint.h>\n"
      "\n"
      "// ----------\n"
      "// Arenas\n"
      "\n"
      "// The bytes of an arena.\n"
      "#define ARENA_BYTES 64u\n"
      "\n"
      "typedef struct Arena Arena;\n"
      "struct Arena\n"
      "{\n"
      "    uint32_t used; // not `}`\n"
      "    char bytes[ARENA_BYTES];\n"
      "};\n"
      "_Static_assert(sizeof(Arena) == 68, \"an arena\");\n"
      "\n"
      "// The units share it.\n"
      "#if defined(UNIT) && UNIT != UNIT_MAIN\n"
      "extern _Thread_local uint32_t arena_shared;\n"
      "#elif defined(UNIT)\n"
      "_Thread_local uint32_t arena_shared;\n"
      "#else\n"
      "static _Thread_local uint32_t arena_shared;\n"
      "#endif\n"
      "\n"
      "// Takes some bytes.\n"
      "static BUSTER_MAYBE_UNUSED char* arena_take(Arena* arena, uint32_t size);\n"
      "\n"
      "// How a host steps.\n"
      "#if FAST\n"
      "#define ARENA_STEP 8u\n"
      "static uint32_t arena_step(uint32_t size)\n"
      "{\n"
      "    return (size + ARENA_STEP - 1u) & ~(ARENA_STEP - 1u);\n"
      "}\n"
      "static int lane_fast = 1;\n"
      "#else\n"
      "static uint32_t arena_step(uint32_t size)\n"
      "{\n"
      "    return size;\n"
      "}\n"
      "#endif\n"
      "\n"
      "static char* arena_take(Arena* arena, uint32_t size)\n"
      "{\n"
      "    char* const taken = arena->bytes + arena->used;\n"
      "    arena->used += arena_step(size);\n"
      "    return taken;\n"
      "}\n"
      "\n"
      "// No prototype stands above it.\n"
      "static uint32_t arena_size(const Arena* arena)\n"
      "{\n"
      "    return arena->used;\n"
      "}\n"
      "\n"
      "// The most.\n"
      "static BUSTER_PLACE uint32_t arena_limit = ARENA_BYTES;\n"
      "\n"
      "typedef enum LaneKind : uint8_t\n"
      "{\n"
      "    LANE_ONE,\n"
      "    LANE_TWO,\n"
      "} LaneKind;\n"
      "extern const char lane_linked[];\n"
      "\n"
      "/* A comment of\n"
      "   two lines. */\n"
      "static uint32_t lane_count(void)\n"
      "{\n"
      "#if SLOW\n"
      "    return 1u;\n"
      "#else\n"
      "    return 2u;\n"
      "#endif\n"
      "}\n"
      "\n"
      "#if UNIT == UNIT_MAIN && MORE_LANES\n"
      "#else\n"
      "static int lane_more;\n"
      "#endif\n"
      "\n"
      "#if defined(UNIT) && UNIT == UNIT_MAIN && defined(REPORTS)\n"
      "static __attribute__((destructor)) void report(void)\n"
      "{\n"
      "}\n"
      "#endif\n"
      "\n"
      "static const char* arena_name(void)\n"
      "{\n"
      "    static uint32_t asked;\n"
      "    asked += 1u;\n"
      "    return asked != 0u ? \"an  arena\" : \"\";\n"
      "}\n"
      "\n"
      "static uint32_t arena_calls(void)\n"
      "{\n"
      "    static uint32_t calls;\n"
      "    calls += 1u;\n"
      "    return calls;\n"
      "}\n" },
    { "src/buster/tools/core.c", "/* Text. */\nstatic unsigned text_step(const char* text)\n{\n    return *text != 0;\n}\n\nstatic unsigned text_length(const char* text)\n{\n    return text_step(text);\n}\n" },
    { "src/buster/tools/user.c", "#include \"core.c\"\n#include \"../lane.c\" // the lanes\nint user;\n" },
    { "src/tests/user.c", "#include <buster/lane.c>\n#include <buster/tools/core.c>\n#include <tests/old.c>\n#include <stdio.h>\nconst char* text = \"#include <buster/lane.c>\";\n" },
    { "src/samples/sample.c", "#include \"../buster/lane.c\"\n" },
    { BUSTER_RESTRUCTURE_MAP, "file tools/old/* ?\nfile tools/lane.c src/buster/lane.c\nfile tools/core.c src/buster/tools/core.c\nfile tools/* src/buster/tools/*\n" },
    { BUSTER_RESTRUCTURE_NAMES, test_names },
    { "src/tests/old.c", "static int old_test;\n" },
};

static const Sample names_after[] = {
    { "src/buster/arena.h",
      "// Arenas.\n"
      "#pragma once\n"
      "\n"
      "#include <stdint.h>\n"
      "\n"
      "// ----------\n"
      "// Arenas\n"
      "\n"
      "// The bytes of an arena.\n"
      "#define ARENA_BYTES 64u\n"
      "\n"
      "typedef struct Arena Arena;\n"
      "struct Arena\n"
      "{\n"
      "    uint32_t used; // not `}`\n"
      "    char bytes[ARENA_BYTES];\n"
      "};\n"
      "_Static_assert(sizeof(Arena) == 68, \"an arena\");\n"
      "\n"
      "// The units share it.\n"
      "extern _Thread_local uint32_t arena_shared;\n"
      "\n"
      "// Takes some bytes.\n"
      "char* arena_take(Arena* arena, uint32_t size);\n"
      "\n"
      "uint32_t arena_size(const Arena* arena);\n"
      "\n"
      "// The most.\n"
      "extern uint32_t arena_limit;\n"
      "\n"
      "uint32_t arena_calls(void);\n" },
    { "src/buster/arena.c",
      "#include \"arena.h\"\n"
      "\n"
      "// How a host steps.\n"
      "#if FAST\n"
      "#define ARENA_STEP 8u\n"
      "static uint32_t arena_step(uint32_t size)\n"
      "{\n"
      "    return (size + ARENA_STEP - 1u) & ~(ARENA_STEP - 1u);\n"
      "}\n"
      "#else\n"
      "static uint32_t arena_step(uint32_t size)\n"
      "{\n"
      "    return size;\n"
      "}\n"
      "#endif\n"
      "\n"
      "char* arena_take(Arena* arena, uint32_t size)\n"
      "{\n"
      "    char* const taken = arena->bytes + arena->used;\n"
      "    arena->used += arena_step(size);\n"
      "    return taken;\n"
      "}\n"
      "\n"
      "// No prototype stands above it.\n"
      "uint32_t arena_size(const Arena* arena)\n"
      "{\n"
      "    return arena->used;\n"
      "}\n"
      "\n"
      "BUSTER_PLACE uint32_t arena_limit = ARENA_BYTES;\n"
      "\n"
      "static const char* arena_name(void)\n"
      "{\n"
      "    static uint32_t asked;\n"
      "    asked += 1u;\n"
      "    return asked != 0u ? \"an  arena\" : \"\";\n"
      "}\n"
      "\n"
      "uint32_t arena_calls(void)\n"
      "{\n"
      "    static uint32_t calls;\n"
      "    calls += 1u;\n"
      "    return calls;\n"
      "}\n" },
    { "src/buster/arena_state.c", "#include \"arena.h\"\n\n_Thread_local uint32_t arena_shared;\n" },
    { "src/buster/lane.h",
      "#pragma once\n"
      "#include \"arena.h\"\n"
      "\n"
      "typedef enum LaneKind : uint8_t\n"
      "{\n"
      "    LANE_ONE,\n"
      "    LANE_TWO,\n"
      "} LaneKind;\n"
      "extern const char lane_linked[];\n"
      "\n"
      "uint32_t lane_count(void);\n" },
    { BUSTER_TEST_LANE,
      "#include \"lane.h\"\n"
      "#define ARENA_TOP 1\n"
      "typedef struct Arena Arena;\n"
      "\n"
      "#if FAST\n"
      "static int lane_fast = 1;\n"
      "#endif\n"
      "\n"
      "/* A comment of\n"
      "   two lines. */\n"
      "uint32_t lane_count(void)\n"
      "{\n"
      "#if SLOW\n"
      "    return 1u;\n"
      "#else\n"
      "    return 2u;\n"
      "#endif\n"
      "}\n"
      "\n"
      "#if UNIT == UNIT_MAIN && MORE_LANES\n"
      "#else\n"
      "static int lane_more;\n"
      "#endif\n" },
    { "src/buster/text.h", "#pragma once\n\nunsigned text_length(const char* text);\n" },
    { "src/buster/text.c", "#include \"text.h\"\n\nstatic unsigned text_step(const char* text)\n{\n    return *text != 0;\n}\n\nunsigned text_length(const char* text)\n{\n    return text_step(text);\n}\n" },
    { "src/buster/tools/user.c", "#include \"../text.c\"\n#include \"../unity.c\" // the lanes\nint user;\n" },
    { "src/tests/user.c", "#include <buster/unity.c>\n#include <buster/text.c>\n#include <tests/old_text.c>\n#include <stdio.h>\nconst char* text = \"#include <buster/lane.c>\";\n" },
    { "src/samples/sample.c", "#include \"../buster/lane.c\"\n" },
    { BUSTER_RESTRUCTURE_NAMES, test_names + sizeof("staged\n") - 1u },
    { "src/tests/old_text.c", "// Its tests.\n\nstatic int old_test;\n" },
};

// A text of the repository with one place replaced; ends the test if there is no such place, or a second one.
static void test_edit(const char* root, const char* path, const char* from, const char* to)
{
    Text text;
    char* const place = formatted("%s/%s", root, path);
    char* const at = file_read(place, &text) ? strstr(text.bytes, from) : NULL;
    if (at == NULL || strstr(at + 1, from) != NULL)
    {
        die("the self-test can't find one `%s` in %s", from, path);
    }
    const char* const changed = formatted("%.*s%s%s", (int)(at - text.bytes), text.bytes, to, at + strlen(from));
    file_write(place, slice_of(changed), 0644);
}

// The same change on a branch from before the move, and by hand after it. Both have to give the same files.
typedef struct NamesChange NamesChange;
struct NamesChange
{
    const char* what;
    const char* from;
    const char* to;
    struct
    {
        const char* path;
        const char* from;
        const char* to;
    } after[3];
};

static const NamesChange names_changes[] = {
    { "a line in a private function", "arena->used += arena_step(size);", "arena->used += arena_step(size + 1u);", { { "src/buster/arena.c", "arena->used += arena_step(size);", "arena->used += arena_step(size + 1u);" } } },
    { "a line in a function that a header declares", "    return arena->used;", "    // counted\n    return arena->used;", { { "src/buster/arena.c", "    return arena->used;", "    // counted\n    return arena->used;" } } },
    { "a comment in front of a prototype", "// Takes some bytes.", "// Takes `size` bytes.", { { "src/buster/arena.h", "// Takes some bytes.", "// Takes `size` bytes." } } },
    { "the head of a function whose declaration the move makes", "arena_size(const Arena* arena)", "arena_size(const Arena* arena, int more)",
      { { "src/buster/arena.h", "arena_size(const Arena* arena)", "arena_size(const Arena* arena, int more)" }, { "src/buster/arena.c", "arena_size(const Arena* arena)", "arena_size(const Arena* arena, int more)" } } },
    { "a value", "arena_limit = ARENA_BYTES;", "arena_limit = 32u;", { { "src/buster/arena.c", "arena_limit = ARENA_BYTES;", "arena_limit = 32u;" } } },
    { "a branch of a condition", "    return size;\n}\n#endif", "    return size + 1u;\n}\n#endif", { { "src/buster/arena.c", "    return size;\n}\n#endif", "    return size + 1u;\n}\n#endif" } } },
    { "a macro", "#define ARENA_BYTES 64u", "#define ARENA_BYTES 128u", { { "src/buster/arena.h", "#define ARENA_BYTES 64u", "#define ARENA_BYTES 128u" } } },
    { "a field", "    uint32_t used; // not `}`", "    uint32_t used; // not `}`\n    uint32_t most;", { { "src/buster/arena.h", "    uint32_t used; // not `}`", "    uint32_t used; // not `}`\n    uint32_t most;" } } },
    { "a new function whose name has a place", "// No prototype stands above it.", "static int arena_new(void)\n{\n    return 3;\n}\n\n// No prototype stands above it.",
      { { "src/buster/arena.c", "// No prototype stands above it.", "static int arena_new(void)\n{\n    return 3;\n}\n\n// No prototype stands above it." } } },
    { "a new function with a header's name", "// No prototype stands above it.", "static int arena_made(void)\n{\n    return 3;\n}\n\n// No prototype stands above it.",
      { { "src/buster/arena.c", "// No prototype stands above it.", "int arena_made(void)\n{\n    return 3;\n}\n\n// No prototype stands above it." },
        { "src/buster/arena.h", "uint32_t arena_size(const Arena* arena);", "int arena_made(void);\n\nuint32_t arena_size(const Arena* arena);" } } },
    { "a new function whose name fits nothing", "/* A comment of", "static int other(void)\n{\n    return 3;\n}\n\n/* A comment of", { { BUSTER_TEST_LANE, "/* A comment of", "static int other(void)\n{\n    return 3;\n}\n\n/* A comment of" } } },
    { "a function that goes", "static char* arena_take(Arena* arena, uint32_t size)\n{\n    char* const taken = arena->bytes + arena->used;\n    arena->used += arena_step(size);\n    return taken;\n}\n\n", "",
      { { "src/buster/arena.c", "char* arena_take(Arena* arena, uint32_t size)\n{\n    char* const taken = arena->bytes + arena->used;\n    arena->used += arena_step(size);\n    return taken;\n}\n\n", "" } } },
    { "a condition inside a function", "#if SLOW\n    return 1u;", "#if SLOW\n    return 4u;", { { BUSTER_TEST_LANE, "#if SLOW\n    return 1u;", "#if SLOW\n    return 4u;" } } },
};

// What a merge can't carry over. It says which file and line, and changes nothing.
static const struct
{
    const char* what;
    const char* path;
    const char* from;
    const char* to;
    const char* says;
} names_refusals[] = {
    { "a changed `static`", BUSTER_TEST_LANE, "static BUSTER_MAYBE_UNUSED char* arena_take", "static char* arena_take", "src/buster/lane.c:28: your branch gives the arena_take prototype `static `where it had `static BUSTER_MAYBE_UNUSED `" },
    { "a `static` that has gone", BUSTER_TEST_LANE, "static uint32_t arena_size", "uint32_t arena_size", "src/buster/lane.c:53: your branch gives the arena_size body ``where it had `static `" },
    { "a branch that the move decides", BUSTER_TEST_LANE, "static _Thread_local uint32_t arena_shared;", "static _Thread_local uint32_t arena_shared = 1u;", "src/buster/lane.c:24: your branch has added `static _Thread_local uint32_t arena_shared = 1u;`" },
    { "a new #include", BUSTER_TEST_LANE, "#include <stdint.h>\n", "#include <stdint.h>\n#include <stdio.h>\n", "src/buster/lane.c:3: your branch has added `#include <stdio.h>`" },
    { "an #include that has gone", BUSTER_TEST_LANE, "#include <stdint.h>\n", "", "src/buster/lane.c: your branch has taken away `#include <stdint.h>`" },
    { "the words at the top", BUSTER_TEST_LANE, "// The old file's own words.", "// The old file's words.", "src/buster/lane.c:1: your branch has added `// The old file's words.`" },
    { "a definition that is made by hand", BUSTER_TEST_LANE, "void report(void)\n{\n", "void report(void)\n{\n    puts(\"\");\n", "src/buster/lane.c:87: your branch has added `puts(\"\");`" },
    { "a new helper in a file that goes", "src/buster/tools/core.c", "static unsigned text_length", "static int helper(void)\n{\n    return 1;\n}\n\nstatic unsigned text_length", "src/buster/tools/core.c:7: helper has no place" },
    { "a definition without a name", BUSTER_TEST_LANE, "/* A comment of", "static int a, b;\n\n/* A comment of", "src/buster/lane.c:68: this definition has no name" },
    { "two definitions on a line", BUSTER_TEST_LANE, "/* A comment of", "static int a; static int b;\n\n/* A comment of", "src/buster/lane.c:68: this definition has no name" },
    { "a condition without an end", BUSTER_TEST_LANE, "/* A comment of", "#if MORE\n/* A comment of", "src/buster/lane.c:68: this #if has no #endif" },
};

// Runs `merge` in a process of its own, since it ends that. What it says goes to `said`.
static int test_merge(const char* root, const char* target, const Pairs* places, Text* said)
{
    const char* const path = formatted("%s.said", root);
    fflush(NULL);
    const pid_t child = fork();
    if (child == 0)
    {
        size_t named = 0u;
        (void)test_redirect(path, "w", stderr);
        (void)test_redirect(path, "a", stdout);
        const bool merged = merge(root, target, places, &named);
        fflush(NULL);
        _exit(merged ? 0 : 1);
    }
    int status = 0;
    const bool ended = child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status);
    (void)file_read(path, said);
    unlink(path);
    return ended ? WEXITSTATUS(status) : -1;
}

// What `modules raw` would write of a tree, by the tool's own cut. `values` say what a unit's macro is, and FAST isn't there.
static void test_rows(const char* root, const Pairs* files, const Values* values, const Meanings* meanings, const char* build, Text* rows)
{
    static const char* const kinds[GIVES_KINDS] = { "function body", "function prototype", "type body", "type name", "type typedef", "table initialized", "table tentative", "table extern", "macro text", "type assertion" };
    for (size_t i = 0u; i < files->count; i += 1u)
    {
        const Slice path = files->items[i].old;
        const Text text = tree_text(root, path);
        Pairs dropped = { 0 };
        const Code code = code_read(path, (Slice){ text.bytes, text.length }, values, meanings, &dropped);
        for (size_t p = 0u; p < code.piece_count; p += 1u)
        {
            const Piece* const piece = &code.pieces[p];
            const bool there = piece->gives < GIVES_OTHER && (piece->branch == BUSTER_RESTRUCTURE_NONE || code.branches[piece->branch].order != 0u);
            const bool assertion = piece->gives == GIVES_ASSERTION;
            // For clang a macro can make a function inline in one unit alone.
            const bool is_inline = piece->is_inline || (strcmp(build, "app/side") == 0 && slice_compare(piece->name, slice_of("arena_size")) == 0);
            const char* const kind = piece->gives == GIVES_BODY && is_inline ? "inline body" : piece->gives < GIVES_OTHER ? kinds[piece->gives] : "";
            const bool object = piece->gives == GIVES_BODY || piece->gives == GIVES_PROTOTYPE || piece->gives == GIVES_INITIALIZED || piece->gives == GIVES_TENTATIVE || piece->gives == GIVES_EXTERN;
            // arena_limit is each unit's own, as a program that is one file makes it by a pragma.
            const bool external = object && !has_word(code_of(&code, piece->first), slice_of("static")) && slice_compare(piece->name, slice_of("arena_limit")) != 0;
            const size_t first = code.lines[piece->first].number;
            const char* const start = formatted("%s %.*s %zu-%zu %zu", build, (int)path.length, path.bytes, first, code.lines[piece->last].number, assertion ? 0u : first);
            // clang's list says what stands before an assertion, and after a move that is something else.
            const Slice name = assertion ? slice_of(values->count != 0u ? "Arena" : "unnamed") : piece->name;
            if (there)
            {
                const char* const row = formatted("%s %s %s %.*s\n", start, kind, external ? "external" : "internal", (int)name.length, name.bytes);
                text_add(rows, row, strlen(row));
            }
            if (there && object && piece->last != piece->first && has_word(code_of(&code, piece->first), slice_of("struct")) && !slice_starts(code_of(&code, piece->first + 1u), slice_of("(")))
            {
                // clang has the structure of such an object as one of its own, without a name.
                const char* const row = formatted("%s type body internal unnamed\n", start);
                text_add(rows, row, strlen(row));
            }
            if (there && piece->alias.length != 0u)
            {
                const char* const row = formatted("%s %s internal %.*s\n", start, kinds[GIVES_ALIAS], (int)piece->alias.length, piece->alias.bytes);
                text_add(rows, row, strlen(row));
            }
        }
    }
}

// clang's list of a tree, as three builds have it: two units of one program, and a program of one unit.
static const char* test_list(const char* root, const Pairs* files, const char* path, bool moved)
{
    Value values[] = { { slice_of("UNIT"), 0, true, true }, { slice_of("UNIT_MAIN"), 0, true, false }, { slice_of("UNIT_SIDE"), 1, true, false } };
    const Values unit = { .items = values, .count = moved ? 0u : 3u };
    Pairs side_files = { 0 };
    for (size_t i = 0u; i < files->count; i += 1u)
    {
        // The unit beside `main` doesn't include the state.
        if (slice_compare(files->items[i].old, slice_of("src/buster/arena_state.c")) != 0)
        {
            pairs_add(&side_files, files->items[i].old, files->items[i].old);
        }
    }
    Text rows = { 0 };
    test_rows(root, files, &unit, NULL, "app/main", &rows);
    values[0].number = 1;
    test_rows(root, &side_files, &unit, NULL, "app/side", &rows);
    values[0].is_defined = false;
    test_rows(root, files, &unit, NULL, "tool", &rows);
    file_write(path, (Slice){ rows.bytes, rows.length }, 0644);
    return path;
}

// Faults in the new tree that leave each name, file and line where it is, or that put something where it doesn't belong.
static const struct
{
    const char* what;
    const char* path;
    const char* from;
    const char* to;
    const char* says; // NULL where the account has to pass
} names_faults[] = {
    { "nothing", "src/buster/arena_state.c", "_Thread_local uint32_t arena_shared;", "_Thread_local uint32_t arena_shared;", NULL },
    { "another number in what is made by hand", BUSTER_TEST_LANE, "    return 2u;", "    return 3u;", NULL },
    { "a body that becomes a prototype", "src/buster/arena.c", "uint32_t arena_size(const Arena* arena)\n{\n    return arena->used;\n}\n", "uint32_t arena_size(const Arena* arena);\n\n\n\n",
      "tool: in its place, arena_size body: the old tree has it, and the new one doesn't" },
    { "an object that becomes a declaration", "src/buster/arena_state.c", "_Thread_local uint32_t arena_shared;", "extern _Thread_local uint32_t arena_shared;", "app: 0 of its units define arena_shared, and it has to be one" },
    { "what the top of one file defines, in another file", "src/buster/arena.h", "#define ARENA_BYTES 64u\n", "#define ARENA_BYTES 64u\n#define ARENA_TOP 1\n", "tool: in its place, ARENA_TOP text: the new tree has it, and the old one doesn't" },
    { "a structure's name alone, in another file than the one whose top has it", "src/buster/text.c", "unsigned text_length(", "typedef struct Arena Arena;\n\nunsigned text_length(", "tool: in its place, Arena typedef: the new tree has it, and the old one doesn't" },
    { "a line that goes", "src/buster/arena.c", "    arena->used += arena_step(size);\n", "\n", "text: the text of arena_take body: the old tree has it, and the new one doesn't" },
    { "another blank in a string", "src/buster/arena.c", "\"an  arena\"", "\"an arena\"", "text: the text of arena_name body: the old tree has it, and the new one doesn't" },
    { "a tab for a blank in a string", "src/buster/arena.c", "\"an  arena\"", "\"an \tarena\"", "text: the text of arena_name body: the old tree has it, and the new one doesn't" },
    { "another blank in a macro", "src/buster/arena.h", "#define ARENA_BYTES 64u", "#define ARENA_BYTES  64u", "text: the text of ARENA_BYTES text: the old tree has it, and the new one doesn't" },
    { "another indentation", "src/buster/arena.c", "    asked += 1u;", "        asked += 1u;", "text: the text of arena_name body: the old tree has it, and the new one doesn't" },
    { "a variable in a function that loses its `static`", "src/buster/arena.c", "    static uint32_t asked;", "    uint32_t asked = 0u;", "text: the text of arena_name body: the old tree has it, and the new one doesn't" },
    { "the same, and nothing else", "src/buster/arena.c", "    static uint32_t asked;", "    uint32_t asked;", "text: the text of arena_name body: the old tree has it, and the new one doesn't" },
    { "a function of its file that loses its `static`", "src/buster/arena.c", "static const char* arena_name(void)", "const char* arena_name(void)", "text: the text of arena_name body: the old tree has it, and the new one doesn't" },
    { "a declared function that keeps its `static`", "src/buster/arena.c", "uint32_t arena_size(const Arena* arena)\n{", "static uint32_t arena_size(const Arena* arena)\n{", "text: the text of arena_size body: the old tree has it, and the new one doesn't" },
    { "a type that loses its body", "src/buster/lane.h", "typedef enum LaneKind : uint8_t\n{\n    LANE_ONE,\n    LANE_TWO,\n} LaneKind;\n", "typedef enum LaneKind LaneKind;\n\n\n\n\n", "LaneKind type: the old tree has it" },
    { "a definition that is there twice", "src/buster/text.c", "unsigned text_length(", "static unsigned text_step(const char* text)\n{\n    return *text != 0;\n}\n\nunsigned text_length(", "text_step body: the new tree has it, and the old one doesn't" },
    { "a definition in another file", BUSTER_TEST_LANE, "/* A comment of", "static unsigned text_other(void)\n{\n    return 0;\n}\n\n/* A comment of", "text_other body: the new tree has it, and the old one doesn't" },
    { "a unit that has the shared object too", "src/buster/arena.c", "BUSTER_PLACE uint32_t arena_limit", "_Thread_local uint32_t arena_shared;\nBUSTER_PLACE uint32_t arena_limit", "app: 2 of its units define arena_shared, and it has to be one" },
    { "an assertion that goes", "src/buster/arena.h", "_Static_assert(sizeof(Arena) == 68, \"an arena\");\n", "", "assertion: the old tree has it, and the new one doesn't" },
};

static int test_account(const Names* names, const char* const* words, Text* said)
{
    const char* const path = formatted("%s.said", words[0]);
    fflush(NULL);
    const pid_t child = fork();
    if (child == 0)
    {
        (void)test_redirect(path, "w", stderr);
        (void)test_redirect("/dev/null", "w", stdout);
        const bool same = account(names, words[0], words[1], words[2], words[3]);
        fflush(NULL);
        _exit(same ? 0 : 1);
    }
    int status = 0;
    const bool ended = child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status);
    (void)file_read(path, said);
    unlink(path);
    return ended ? WEXITSTATUS(status) : -1;
}

static bool test_says(int status, int wanted, const Text* said, const char* says, const char* what)
{
    const bool good = status == wanted && (says == NULL || strstr(said->bytes, says) != NULL);
    return test_expect(good, formatted("%s: status %d for %d, and it says\n%s", what, status, wanted, said->bytes));
}

// Whether a list is out of force, which the rule for receipts reads by itself (moves.h), because this file has to stand alone on a branch. In the repository the two
// are held against each other here. A list that is refused isn't out of force.
#if defined(__has_include)
#if __has_include("moves.h")
#define BUSTER_RESTRUCTURE_MOVES 1
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#include "moves.h"
#pragma GCC diagnostic pop
#endif
#endif

static bool self_test_staged(void)
{
    bool ok = true;
#if defined(BUSTER_RESTRUCTURE_MOVES)
    for (uint32_t i = 0u; i < BUSTER_MOVES_STAGED_CASES; i += 1u)
    {
        fflush(stdout);
        const pid_t child = fork();
        if (child == 0)
        {
            const int nothing = open("/dev/null", O_WRONLY);
            _exit(dup2(nothing, STDOUT_FILENO) >= 0 && dup2(nothing, STDERR_FILENO) >= 0 && names_read(slice_of(moves_staged_cases[i].list), "the test's list").staged ? 10 : 11);
        }
        int status = 0;
        const bool ended = child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status);
        ok = test_expect(ended && (WEXITSTATUS(status) == 10) == moves_staged_cases[i].staged, moves_staged_cases[i].list) && ok;
    }
    ok = test_expect(moves_test_staged(), "moves.h reads `staged` in another way") && ok;
#endif
    return ok;
}

// The definitions: a small file with one of each case is taken apart, and branches come over that.
static bool self_test_names(const char* root)
{
    const Pairs none = { 0 };
    Text said = { 0 };
    git(root, "init", "--quiet", "--initial-branch=main");
    test_write(root, names_before, sizeof(names_before) / sizeof(names_before[0]));
    test_commit(root, "before");
    git(root, "tag", "staged");
    const Map map = map_read(slice_of(names_before[5].text), "the test's map");
    Names names = names_read(slice_of(test_names), "the test's list");
    bool ok = test_expect(names.staged && check_names(root, &names) == 0u, "a list that is only staged counts for check");

    // The move, all of it and once.
    ok = test_expect(apply_names(root, &names, BUSTER_RESTRUCTURE_NAMES, &(Learned){ 0 }) == 0u, "the move finds a problem") && ok;
    ok = test_same(root, names_after, sizeof(names_after) / sizeof(names_after[0])) && ok;
    ok = test_expect(access(formatted("%s/src/buster/tools/core.c", root), F_OK) != 0, "a file stays that has nothing left") && ok;
    ok = test_expect(git(root, "diff", "--name-only")[0] == 0 && git(root, "ls-files", "--others")[0] == 0, "the move leaves something out of the index") && ok;
    test_commit(root, "the definitions move");
    git(root, "tag", "moved");
    names = names_read(slice_of(names_after[10].text), "the test's list");
    ok = test_expect(!names.staged && check_names(root, &names) == 0u, "check fails on the moved definitions") && ok;
    ok = test_expect(apply_names(root, &names, BUSTER_RESTRUCTURE_NAMES, &(Learned){ 0 }) == 0u && git(root, "status", "--porcelain")[0] == 0, "a second move changes something") && ok;

    // Definitions in a file that they have left, and a file that is back.
    test_edit(root, BUSTER_TEST_LANE, "#include \"lane.h\"\n", "#include \"lane.h\"\nstatic int arena_stray(void)\n{\n    return 1;\n}\nstatic int arena_declared(void);\n");
    file_write(formatted("%s/src/buster/tools/core.c", root), slice_of("static int helper;\n"), 0644);
    ok = test_expect(check_names(root, &names) == 2u, "check doesn't find one definition each in a file that has it no more, and in one that is gone") && ok;
    // What the top of lane.c defines is in its place there, and nowhere else.
    file_write(formatted("%s/src/buster/tools/core.c", root), slice_of("#define ARENA_TOP 1\n"), 0644);
    ok = test_expect(check_names(root, &names) == 2u, "check passes over a name in another file than the one whose top defines it") && ok;
    git(root, "reset", "--quiet", "--hard");
    git(root, "clean", "-fdq");

    // clang's lists of both trees, with a fault in the new one.
    Pairs old_files = { 0 };
    Pairs new_files = { 0 };
    pairs_add(&old_files, slice_of(BUSTER_TEST_LANE), (Slice){ 0 });
    pairs_add(&old_files, slice_of("src/buster/tools/core.c"), (Slice){ 0 });
    pairs_add(&old_files, slice_of("src/tests/old.c"), (Slice){ 0 });
    pairs_add(&new_files, slice_of("src/tests/old_text.c"), (Slice){ 0 });
    for (size_t i = 0u; i < 7u; i += 1u)
    {
        pairs_add(&new_files, slice_of(names_after[i].path), (Slice){ 0 });
    }
    const char* const old_tree = formatted("%s.old", root);
    git(root, "worktree", "add", "--quiet", "--detach", (char*)old_tree, "staged");
    const char* const old_list = test_list(old_tree, &old_files, formatted("%s.old/list", root), false);
    for (size_t i = 0u; i < sizeof(names_faults) / sizeof(names_faults[0]); i += 1u)
    {
        test_edit(root, names_faults[i].path, names_faults[i].from, names_faults[i].to);
        const char* const new_list = test_list(root, &new_files, formatted("%s.old/new", root), true);
        const char* const words[] = { old_tree, old_list, root, new_list };
        const int status = test_account(&names, words, &said);
        ok = test_says(status, names_faults[i].says == NULL ? 0 : 1, &said, names_faults[i].says, names_faults[i].what) && ok;
        git(root, "reset", "--quiet", "--hard");
    }
    // A declaration that clang has and the cut doesn't, so that the cut can't be trusted.
    const char* const new_list = test_list(root, &new_files, formatted("%s.old/new", root), true);
    Text rows;
    (void)file_read(new_list, &rows);
    const char* const ghost = "tool " BUSTER_TEST_LANE " 3-3 3 function prototype internal ghost\n";
    text_add(&rows, ghost, strlen(ghost));
    file_write(new_list, (Slice){ rows.bytes, rows.length }, 0644);
    const char* const words[] = { old_tree, old_list, root, new_list };
    ok = test_says(test_account(&names, words, &said), 1, &said, "after: clang has the prototype ghost at src/buster/lane.c:3, and the cut doesn't", "a cut that differs from clang's list") && ok;
    // An assertion that one program doesn't see any more.
    (void)test_list(root, &new_files, new_list, true);
    Text seen;
    Text left = { 0 };
    (void)file_read(new_list, &seen);
    Slice lines = { seen.bytes, seen.length };
    for (Slice line; slice_line(&lines, &line);)
    {
        const bool goes = slice_starts(line, slice_of("tool ")) && memmem(line.bytes, line.length, " assertion ", strlen(" assertion ")) != NULL;
        text_add(&left, line.bytes, goes ? 0u : line.length);
        text_add(&left, "\n", goes ? 0u : 1u);
    }
    file_write(new_list, (Slice){ left.bytes, left.length }, 0644);
    ok = test_says(test_account(&names, words, &said), 1, &said, "tool: in its place, _Static_assert(sizeof(Arena) == 68", "an assertion that one program doesn't see any more") && ok;
    // A program that has given up an old file: the list has to name each definition, and the program has to have given it up.
    static const struct
    {
        const char* line; // of the list, or none
        bool gives_up;
        const char* says; // NULL where the account has to pass
    } given_up[] = {
        { "", false, NULL },
        { "without tool text_length text_step\n", true, NULL },
        { "without to* text_length\nwithout tool text_step\n", true, NULL },
        { "", true, "tool: in its place, text_step body: the old tree has it, and the new one doesn't" },
        { "without tool text_step\n", true, "tool: in its place, text_length body: the old tree has it, and the new one doesn't" },
        { "without tool text_length text_step\n", false, "tool: in its place, text_step body: the new tree has it, and the old one doesn't" },
        { "without tool text_length text_step text_none\n", true, "tool never had text_none of src/buster/tools/core.c, which a line `without` names" },
        { "without tools text_length text_step\n", true, "tools never had text_step of src/buster/tools/core.c, which a line `without` names" },
    };
    for (size_t i = 0u; i < sizeof(given_up) / sizeof(given_up[0]); i += 1u)
    {
        Text with = { 0 };
        const char* const at = strstr(names_after[10].text, "to src/buster/text.c text_*\n");
        text_add(&with, names_after[10].text, (size_t)(at - names_after[10].text));
        text_add(&with, given_up[i].line, strlen(given_up[i].line));
        text_add(&with, at, strlen(at));
        const Names given = names_read((Slice){ with.bytes, with.length }, "the test's list");
        const char* const list = test_list(root, &new_files, formatted("%s.old/new", root), true);
        Text whole;
        Text kept = { 0 };
        (void)file_read(list, &whole);
        Slice rest = { whole.bytes, whole.length };
        for (Slice line; slice_line(&rest, &line);)
        {
            const bool goes = given_up[i].gives_up && slice_starts(line, slice_of("tool src/buster/text."));
            text_add(&kept, line.bytes, goes ? 0u : line.length);
            text_add(&kept, "\n", goes ? 0u : 1u);
        }
        file_write(list, (Slice){ kept.bytes, kept.length }, 0644);
        const char* const program_words[] = { old_tree, old_list, root, list };
        ok = test_says(test_account(&given, program_words, &said), given_up[i].says == NULL ? 0 : 1, &said, given_up[i].says, "a program that gives up a file") && ok;
    }
    git(root, "worktree", "remove", "--force", (char*)old_tree);

    // The same change before the move, on a branch that comes over it, and after it.
    for (size_t i = 0u; i < sizeof(names_changes) / sizeof(names_changes[0]); i += 1u)
    {
        const NamesChange* const change = &names_changes[i];
        git(root, "checkout", "--quiet", "--detach", "moved");
        for (size_t k = 0u; k < 3u && change->after[k].path != NULL; k += 1u)
        {
            test_edit(root, change->after[k].path, change->after[k].from, change->after[k].to);
        }
        const char* const by_hand = (git(root, "add", "--all"), git(root, "write-tree"));
        git(root, "reset", "--quiet", "--hard");
        git(root, "checkout", "--quiet", "--detach", "staged");
        test_edit(root, BUSTER_TEST_LANE, change->from, change->to);
        test_commit(root, "a change");
        const int status = test_merge(root, "moved", &none, &said);
        const bool same = status == 0 && strcmp(git(root, "rev-parse", "HEAD^{tree}"), by_hand) == 0;
        ok = test_expect(same, formatted("%s: a branch over the move has other files than the same change after it (status %d)\n%s%s", change->what, status, said.bytes, status == 0 ? git(root, "diff", (char*)by_hand, "HEAD") : "")) && ok;
        ok = test_says(test_merge(root, "moved", &none, &said), 2, &said, "this branch has every move of moved already: use git merge", "a second merge") && ok;
    }

    // What can't be carried over. Nothing changes then.
    for (size_t i = 0u; i < sizeof(names_refusals) / sizeof(names_refusals[0]); i += 1u)
    {
        git(root, "checkout", "--quiet", "--detach", "staged");
        test_edit(root, names_refusals[i].path, names_refusals[i].from, names_refusals[i].to);
        test_commit(root, "a change");
        const char* const before = test_state(root);
        const int status = test_merge(root, "moved", &none, &said);
        ok = test_says(status, 2, &said, names_refusals[i].says, names_refusals[i].what) && ok;
        ok = test_expect(strcmp(before, test_state(root)) == 0, formatted("%s: a merge that is refused changes something", names_refusals[i].what)) && ok;
    }
    // With a place of its own the helper goes along.
    git(root, "checkout", "--quiet", "--detach", "staged");
    test_edit(root, "src/buster/tools/core.c", "static unsigned text_length", "static int helper(void)\n{\n    return 1;\n}\n\nstatic unsigned text_length");
    test_commit(root, "a helper");
    Pairs places = { 0 };
    pairs_add(&places, slice_of("helper"), slice_of("src/buster/text.c"));
    ok = test_says(test_merge(root, "moved", &places, &said), 0, &said, "new: helper of src/buster/tools/core.c:7 goes to src/buster/text.c", "a helper with a place") && ok;
    Text text;
    ok = test_expect(file_read(formatted("%s/src/buster/text.c", root), &text) && strstr(text.bytes, "static int helper(void)") != NULL, "a helper with a place isn't there") && ok;

    // The stages: before both moves, with the list only staged, and with it in force.
    git(root, "checkout", "--quiet", "--orphan", "first");
    git(root, "rm", "-r", "--quiet", "--force", ".");
    file_write(formatted("%s/tools/lane.c", root), slice_of(names_before[0].text), 0644);
    file_write(formatted("%s/tools/core.c", root), slice_of(names_before[1].text), 0644);
    file_write(formatted("%s/tools/user.c", root), slice_of("#include \"core.c\"\nint user;\n"), 0644);
    file_write(formatted("%s/src/tests/old.c", root), slice_of("static int old_test;\n"), 0644);
    file_write(formatted("%s/tools/old/known.c", root), slice_of("int known;\n"), 0644);
    test_commit(root, "before the files moved");
    git(root, "branch", "topic");
    ok = test_expect(apply(root, &map, &(Left){ 0 }) == 0u, "the files move with something left") && ok;
    git(root, "rm", "--quiet", "tools/old/known.c");
    file_write(formatted("%s/%s", root, BUSTER_RESTRUCTURE_MAP), slice_of(names_before[5].text), 0644);
    test_commit(root, "the files move");
    file_write(formatted("%s/%s", root, BUSTER_RESTRUCTURE_NAMES), slice_of(test_names), 0644);
    test_commit(root, "the list is staged");
    git(root, "tag", "stage-staged");
    const Names staged = names_read(slice_of(test_names), "the test's list");
    ok = test_expect(apply_names(root, &staged, BUSTER_RESTRUCTURE_NAMES, &(Learned){ 0 }) == 0u, "the move finds a problem behind the other one") && ok;
    test_commit(root, "the definitions move");
    git(root, "tag", "stage-moved");
    git(root, "checkout", "--quiet", "topic");
    test_edit(root, "tools/lane.c", "arena->used += arena_step(size);", "arena->used += arena_step(size + 1u);");
    file_write(formatted("%s/tools/old/new.c", root), slice_of("int new;\n"), 0644);
    test_commit(root, "a change");
    ok = test_says(test_merge(root, "stage-staged", &none, &said), 0, &said, "restructure: merged stage-staged", "a merge of the first stage") && ok;
    ok = test_expect(strstr(said.bytes, "tools/old/new.c can't stay") != NULL && strstr(said.bytes, "known.c") == NULL, "a merge names other files without a place than the branch's own") && ok;
    ok = test_expect(file_read(formatted("%s/%s", root, BUSTER_TEST_LANE), &text) && strstr(text.bytes, "arena_step(size + 1u)") != NULL && access(formatted("%s/src/buster/arena.c", root), F_OK) != 0, "a list that is only staged moves something in a merge") && ok;
    ok = test_says(test_merge(root, "stage-moved", &none, &said), 0, &said, "restructure: merged stage-moved", "a merge of the second stage") && ok;
    const char* const twice = git(root, "rev-parse", "HEAD^{tree}");
    git(root, "checkout", "--quiet", "--detach", "HEAD^1^1");
    ok = test_says(test_merge(root, "stage-moved", &none, &said), 0, &said, "restructure: merged stage-moved", "a merge over both moves") && ok;
    ok = test_expect(strcmp(git(root, "rev-parse", "HEAD^{tree}"), twice) == 0 && file_read(formatted("%s/src/buster/arena.c", root), &text) && strstr(text.bytes, "arena_step(size + 1u)") != NULL, "a merge over both moves has other files than one after the other") && ok;
    return ok;
}

// ---------------------------------------------------------------------------
// The self-test of the second list, and of what only it needs
// ---------------------------------------------------------------------------

// The first list of this test has moved the bases when the second one takes the files of the linker apart.
static const char test_first_list[] =
    "staged\n"
    "file src/buster/base.c\n"
    "to src/buster/one.c *\n"
    "in src/buster/one.h base_*\n"
    "include src/buster/one.c\n"
    "new src/buster/one.h\n| #pragma once\n"
    "new src/buster/one.c\n| #include \"one.h\"\n";

static const char test_second_list[] =
    "staged\n"
    "units app\n"
    "file src/buster/linker/link.c\n"
    "decide UNIT=- UNIT_SIDE=3 UNIT_OTHER=1\n"
    "decide STANDALONE=1\n"
    "means ENTRY static\n"
    "means ALWAYS inline\n"
    "size link_table=3 link_names=2\n"
    "gone ENTRY STANDALONE\n"
    "to src/buster/linker/link.c *\n"
    "in src/buster/linker/link.h ALWAYS LinkKind LINK_FIRST link_open link_fast link_table link_names link_main\n"
    "include src/buster/linker/link.h\n"
    "new src/buster/linker/link.h\n| #pragma once\n| #include <buster/one.h>\n"
    "new src/buster/linker/link.c\n| #include \"link.h\"\n";

#define BUSTER_TEST_SECOND restructure_lists[1]
#define BUSTER_TEST_LINK "src/buster/linker/link.c"

static const Sample lists_before[] = {
    { "src/buster/base.c", "static int base_step = 1;\n\nstatic int base_next(int a)\n{\n    return a + base_step;\n}\n" },
    { BUSTER_TEST_LINK,
      "// The linkage of what other units call.\n"
      "#ifndef ENTRY\n"
      "#define ENTRY static\n"
      "#endif\n"
      "#define ALWAYS static inline __attribute__((always_inline))\n"
      "\n"
      "#if !defined(UNIT)\n"
      "#define STANDALONE 1\n"
      "#elif UNIT == UNIT_SIDE\n"
      "#define STANDALONE 1\n"
      "#else\n"
      "#define STANDALONE 0\n"
      "#endif\n"
      "\n"
      "// Without a name.\n"
      "enum\n"
      "{\n"
      "    LINK_FIRST = 2,\n"
      "    LINK_SECOND,\n"
      "};\n"
      "\n"
      "// Opens it.\n"
      "#if !defined(UNIT) || UNIT == UNIT_SIDE\n"
      "ENTRY BUSTER_MAYBE_UNUSED int link_open(int a);\n"
      "#else\n"
      "BUSTER_MAYBE_UNUSED int link_open(int a);\n"
      "#endif\n"
      "\n"
      "// Its own.\n"
      "ENTRY int link_own(void)\n"
      "{\n"
      "    return LINK_SECOND;\n"
      "}\n"
      "\n"
      "// How many there are is counted.\n"
      "static const int link_table[] = { 1, 2, 3 };\n"
      "static const char* const link_names[] =\n"
      "{\n"
      "    \"[]\",\n"
      "    \"b\",\n"
      "};\n"
      "static const int link_lengths[] = { 1 };\n"
      "static const struct\n"
      "{\n"
      "    int one;\n"
      "} link_places[] = { { 1 } };\n"
      "\n"
      "ALWAYS int link_fast(int a)\n"
      "{\n"
      "    return base_next(a);\n"
      "}\n"
      "\n"
      "ENTRY int link_open(int a)\n"
      "{\n"
      "    return link_fast(a) + link_table[0] + link_lengths[0] + link_own();\n"
      "}\n"
      "\n"
      "#if STANDALONE\n"
      "static int link_main(void)\n"
      "{\n"
      "    return link_open(1);\n"
      "}\n"
      "#endif\n" },
    { "src/buster/ld.c", "#include <buster/base.c>\n#include <buster/linker/link.c>\n" },
    { BUSTER_RESTRUCTURE_MAP, "file tools/* src/buster/tools/*\n" },
    { BUSTER_RESTRUCTURE_NAMES, test_first_list },
};

static const Sample lists_after[] = {
    { "src/buster/one.h", "#pragma once\n\nextern int base_step;\n\nint base_next(int a);\n" },
    { "src/buster/one.c", "#include \"one.h\"\n\nint base_step = 1;\n\nint base_next(int a)\n{\n    return a + base_step;\n}\n" },
    { "src/buster/linker/link.h",
      "#pragma once\n"
      "#include <buster/one.h>\n"
      "\n"
      "#define ALWAYS static inline __attribute__((always_inline))\n"
      "\n"
      "// Without a name.\n"
      "enum\n"
      "{\n"
      "    LINK_FIRST = 2,\n"
      "    LINK_SECOND,\n"
      "};\n"
      "\n"
      "// Opens it.\n"
      "int link_open(int a);\n"
      "\n"
      "// How many there are is counted.\n"
      "extern const int link_table[3];\n"
      "extern const char* const link_names[2];\n"
      "\n"
      "ALWAYS int link_fast(int a)\n"
      "{\n"
      "    return base_next(a);\n"
      "}\n"
      "\n"
      "int link_main(void);\n" },
    { BUSTER_TEST_LINK,
      "#include \"link.h\"\n"
      "\n"
      "// Its own.\n"
      "static int link_own(void)\n"
      "{\n"
      "    return LINK_SECOND;\n"
      "}\n"
      "\n"
      "const int link_table[] = { 1, 2, 3 };\n"
      "const char* const link_names[] =\n"
      "{\n"
      "    \"[]\",\n"
      "    \"b\",\n"
      "};\n"
      "static const int link_lengths[] = { 1 };\n"
      "static const struct\n"
      "{\n"
      "    int one;\n"
      "} link_places[] = { { 1 } };\n"
      "\n"
      "int link_open(int a)\n"
      "{\n"
      "    return link_fast(a) + link_table[0] + link_lengths[0] + link_own();\n"
      "}\n"
      "\n"
      "int link_main(void)\n"
      "{\n"
      "    return link_open(1);\n"
      "}\n" },
    { "src/buster/ld.c", "#include <buster/one.c>\n#include <buster/linker/link.h>\n" },
    { BUSTER_RESTRUCTURE_NAMES, test_first_list + sizeof("staged\n") - 1u },
};

// Whether the tree of HEAD is the same as another one's.
static bool test_tree(const char* root, const char* other)
{
    return strcmp(git(root, "rev-parse", "HEAD^{tree}"), git(root, "rev-parse", formatted("%s^{tree}", other))) == 0;
}

// Two lists, one after the other, and a branch from before both, from between them, and from behind.
static bool self_test_lists(const char* root)
{
    const Pairs none = { 0 };
    Text said = { 0 };
    git(root, "init", "--quiet", "--initial-branch=main");
    test_write(root, lists_before, sizeof(lists_before) / sizeof(lists_before[0]));
    // One file of the second list comes after the first commit.
    remove(formatted("%s/%s", root, BUSTER_TEST_LINK));
    test_commit(root, "without a file that comes later");
    git(root, "tag", "older");
    test_write(root, lists_before, sizeof(lists_before) / sizeof(lists_before[0]));
    test_commit(root, "before");
    git(root, "tag", "before");
    const Names first = names_read(slice_of(test_first_list), "the test's first list");
    const Names second = names_read(slice_of(test_second_list), "the test's second list");
    bool ok = test_expect(apply_names(root, &first, BUSTER_RESTRUCTURE_NAMES, &(Learned){ 0 }) == 0u, "the first move finds a problem");
    file_write(formatted("%s/%s", root, BUSTER_TEST_SECOND), slice_of(test_second_list), 0644);
    test_commit(root, "the first move, and the second one's list");
    git(root, "tag", "between");
    ok = test_expect(apply_names(root, &second, BUSTER_TEST_SECOND, &(Learned){ 0 }) == 0u, "the second move finds a problem") && ok;
    ok = test_same(root, lists_after, sizeof(lists_after) / sizeof(lists_after[0])) && ok;
    ok = test_same(root, &(Sample){ BUSTER_TEST_SECOND, test_second_list + sizeof("staged\n") - 1u }, 1u) && ok;
    test_commit(root, "the second move");
    git(root, "tag", "behind");

    // Whoever has the second move has the first one too, also if a file that it made has gone since.
    const Names both[] = { first, second };
    git(root, "rm", "--quiet", "src/buster/one.h");
    Tree fewer = { 0 };
    tree_files(&fewer, root);
    ok = test_expect(!names_moved(&fewer, &first) && later_moved(root, both, 2u, 0u) && !later_moved(root, both, 2u, 1u), "the second move doesn't say that the first one was made") && ok;
    git(root, "checkout", "--quiet", "--force", "between");
    ok = test_expect(!later_moved(root, both, 2u, 0u), "a list that hasn't moved says that the one in front of it has") && ok;
    git(root, "checkout", "--quiet", "--force", "main");

    // Both are in force: nothing moves again, and check looks at both.
    const Names forced = names_read(slice_of(test_second_list + sizeof("staged\n") - 1u), "the test's second list");
    ok = test_expect(apply_names(root, &forced, BUSTER_TEST_SECOND, &(Learned){ 0 }) == 0u && git(root, "status", "--porcelain")[0] == 0, "the second move changes something the second time") && ok;
    ok = test_expect(check_names(root, &forced) == 0u, "check fails on the second move's definitions") && ok;
    test_edit(root, BUSTER_TEST_LINK, "// Its own.\n", "ALWAYS int link_fast(int a)\n{\n    return a;\n}\n\n// Its own.\n");
    ok = test_expect(check_names(root, &forced) == 1u, "check passes over a function of the header that is back, and whose macro says that it is inline") && ok;
    git(root, "reset", "--quiet", "--hard");

    // The account of the second move, with clang's lists as the cut gives them: a program of one unit, where nobody defines UNIT.
    Pairs old_files = { 0 };
    Pairs new_files = { 0 };
    pairs_add(&old_files, slice_of(BUSTER_TEST_LINK), (Slice){ 0 });
    pairs_add(&new_files, slice_of("src/buster/linker/link.h"), (Slice){ 0 });
    pairs_add(&new_files, slice_of(BUSTER_TEST_LINK), (Slice){ 0 });
    const char* const old_tree = formatted("%s.old", root);
    git(root, "worktree", "add", "--quiet", "--detach", (char*)old_tree, "between");
    static const struct
    {
        const char* what;
        const char* path;
        const char* from;
        const char* to;
        const char* says; // NULL where the account has to pass
    } faults[] = {
        { "nothing", BUSTER_TEST_LINK, "// Its own.", "// Its own.", NULL },
        { "a macro that means `static` and stays", BUSTER_TEST_LINK, "static int link_own", "ENTRY int link_own", "text: the text of link_own body: the old tree has it, and the new one doesn't" },
        { "a function of its file without `static`", BUSTER_TEST_LINK, "static int link_own", "int link_own", "text: the text of link_own body: the old tree has it, and the new one doesn't" },
        { "a function that a macro makes inline, in another way", "src/buster/linker/link.h", "ALWAYS int link_fast", "static inline int link_fast", "text: the text of link_fast body: the old tree has it, and the new one doesn't" },
        { "a function that is there twice", "src/buster/linker/link.h", "int link_main(void);\n", "int link_main(void);\nstatic int link_own(void)\n{\n    return LINK_SECOND;\n}\n",
          "app: in its place, link_own body: the new tree has it, and the old one doesn't" },
        { "a table that no unit defines", BUSTER_TEST_LINK, "const int link_table[] = { 1, 2, 3 };\n", "", "app: 0 of its units define link_table, and it has to be one" },
        { "an enumeration without a name that loses a constant", "src/buster/linker/link.h", "    LINK_SECOND,\n", "", "text: the text of LINK_FIRST type: the old tree has it, and the new one doesn't" },
    };
    for (size_t i = 0u; i < sizeof(faults) / sizeof(faults[0]); i += 1u)
    {
        // Before the move two units of a program each have some of the file, and one more program has all of it. After it one unit has the file, and the
        // other one the header.
        const Meanings* const meanings = &forced.sections[0].meanings;
        const Values nothing = { 0 };
        Text old_rows = { 0 };
        Text new_rows = { 0 };
        test_edit(root, faults[i].path, faults[i].from, faults[i].to);
        for (size_t u = 0u; u < 3u; u += 1u)
        {
            static const char* const builds[] = { "ld", "app/side", "app/other" };
            static const char* const new_builds[] = { "ld", "app/link", "app/ld" };
            Value units[] = { { slice_of("UNIT"), u == 1u ? 3 : 1, u != 0u, true }, { slice_of("UNIT_SIDE"), 3, true, false }, { slice_of("STANDALONE"), u != 2u, true, true } };
            const Pairs header = { .items = new_files.items, .count = u == 2u ? 1u : 2u };
            test_rows(old_tree, &old_files, &(Values){ .items = units, .count = 3u }, meanings, builds[u], &old_rows);
            test_rows(root, &header, &nothing, meanings, new_builds[u], &new_rows);
        }
        const char* const old_list = formatted("%s.old/list", root);
        const char* const new_list = formatted("%s.old/new", root);
        file_write(old_list, (Slice){ old_rows.bytes, old_rows.length }, 0644);
        file_write(new_list, (Slice){ new_rows.bytes, new_rows.length }, 0644);
        const char* const words[] = { old_tree, old_list, root, new_list };
        const int status = test_account(&forced, words, &said);
        ok = test_says(status, faults[i].says == NULL ? 0 : 1, &said, faults[i].says, faults[i].what) && ok;
        git(root, "reset", "--quiet", "--hard");
    }
    git(root, "worktree", "remove", "--force", (char*)old_tree);

    // A size for something that isn't a table.
    git(root, "checkout", "--quiet", "--detach", "between");
    Text wrong_list = { 0 };
    text_add(&wrong_list, test_second_list, strlen(test_second_list));
    char* const at = strstr(wrong_list.bytes, "size link_table=3");
    memcpy(at, "size link_open=33", strlen("size link_open=33"));
    const Names wrong = names_read((Slice){ wrong_list.bytes, wrong_list.length }, "the test's second list");
    test_edit(root, BUSTER_TEST_LINK, "ENTRY BUSTER_MAYBE_UNUSED int link_open(int a);\n", "");
    ok = test_expect(apply_names(root, &wrong, NULL, &(Learned){ 0 }) == 1u, "a size for a function is no problem") && ok;
    git(root, "reset", "--quiet", "--hard");

    // The same two changes on a branch from before both moves, from between them, and from behind.
    git(root, "checkout", "--quiet", "--detach", "behind");
    test_edit(root, "src/buster/one.c", "return a + base_step;", "return a - base_step;");
    test_edit(root, BUSTER_TEST_LINK, "return LINK_SECOND;", "return LINK_FIRST;");
    test_commit(root, "by hand");
    git(root, "tag", "by-hand");
    git(root, "checkout", "--quiet", "--detach", "before");
    test_edit(root, "src/buster/base.c", "return a + base_step;", "return a - base_step;");
    test_edit(root, BUSTER_TEST_LINK, "return LINK_SECOND;", "return LINK_FIRST;");
    test_commit(root, "a change from before both");
    git(root, "tag", "early");
    ok = test_says(test_merge(root, "behind", &none, &said), 0, &said, "restructure: merged behind", "a merge over two lists") && ok;
    ok = test_expect(test_tree(root, "by-hand"), "a merge over two lists has other files than the same change by hand") && ok;
    git(root, "checkout", "--quiet", "--detach", "early");
    ok = test_says(test_merge(root, "between", &none, &said), 0, &said, "restructure: merged between", "a merge over the first list") && ok;
    ok = test_expect(access(formatted("%s/src/buster/linker/link.h", root), F_OK) != 0, "a merge over the first list makes the second move") && ok;
    ok = test_says(test_merge(root, "behind", &none, &said), 0, &said, "restructure: merged behind", "a merge over the second list") && ok;
    ok = test_expect(test_tree(root, "by-hand"), "a merge over one list after the other has other files than over both") && ok;
    ok = test_says(test_merge(root, "behind", &none, &said), 2, &said, "this branch has every move of behind already: use git merge", "a third merge") && ok;
    // A branch that is older than one of the files, which then comes as it is on the other side.
    git(root, "checkout", "--quiet", "--detach", "behind");
    test_edit(root, "src/buster/one.c", "return a + base_step;", "return a - base_step;");
    test_commit(root, "one change by hand");
    git(root, "tag", "one-by-hand");
    git(root, "checkout", "--quiet", "--detach", "older");
    test_edit(root, "src/buster/base.c", "return a + base_step;", "return a - base_step;");
    test_commit(root, "a change from before a file");
    git(root, "tag", "earliest");
    ok = test_says(test_merge(root, "behind", &none, &said), 0, &said, "restructure: merged behind", "a merge into a branch that is older than a file") && ok;
    ok = test_expect(test_tree(root, "one-by-hand"), "a merge into a branch that is older than a file has other files than the same change by hand") && ok;
    // One that the branch has deleted is a problem as before.
    git(root, "checkout", "--quiet", "--detach", "before");
    git(root, "rm", "--quiet", BUSTER_TEST_LINK);
    test_commit(root, "a file that moves is gone");
    ok = test_says(test_merge(root, "behind", &none, &said), 2, &said, "restructure: " BUSTER_TEST_LINK " isn't there", "a merge into a branch that has deleted a file") && ok;
    // What the second move can't carry over stops the whole of it.
    git(root, "checkout", "--quiet", "--detach", "before");
    test_edit(root, BUSTER_TEST_LINK, "#define STANDALONE 0\n", "#define STANDALONE 2\n");
    test_commit(root, "a change to what the second move decides");
    const char* const before = test_state(root);
    ok = test_says(test_merge(root, "behind", &none, &said), 2, &said, "link.c:12: your branch has added `#define STANDALONE 2`, which has no place after the move", "a change to what the second move decides") && ok;
    ok = test_expect(strcmp(before, test_state(root)) == 0, "a merge that the second list refuses changes something") && ok;
    return ok;
}

static bool self_test(void)
{
    char* root = formatted("%s/restructure-test-XXXXXX", getenv("TMPDIR") != NULL ? getenv("TMPDIR") : "/tmp");
    if (mkdtemp(root) == NULL)
    {
        die("can't make %s", root);
    }
    // A repository of its own, whatever the user's settings and hooks are.
    static const char* const settings[][2] = {
        { "GIT_CONFIG_GLOBAL", "/dev/null" }, { "GIT_CONFIG_SYSTEM", "/dev/null" }, { "GIT_AUTHOR_NAME", "a" }, { "GIT_AUTHOR_EMAIL", "a@a" }, { "GIT_COMMITTER_NAME", "a" }, { "GIT_COMMITTER_EMAIL", "a@a" },
    };
    for (size_t i = 0u; i < sizeof(settings) / sizeof(settings[0]); i += 1u)
    {
        setenv(settings[i][0], settings[i][1], 1);
    }
    unsetenv("GIT_DIR");
    unsetenv("GIT_INDEX_FILE");
    unsetenv("GIT_WORK_TREE");
    const Map map = map_read(slice_of(test_map), "the test's map");
    bool ok_mode = true;
    git(root, "init", "--quiet", "--initial-branch=main");
    test_write(root, test_before, sizeof(test_before) / sizeof(test_before[0]));
    ok_mode = chmod(formatted("%s/run.sh", root), 0755) == 0;
    test_commit(root, "before");
    git(root, "branch", "topic");

    bool ok = test_expect(!check(root, &map), "check passes on files in old places");
    ok = test_refusals(root, NULL) && ok;
    ok = test_full_disk(root) && ok;
    ok = test_expect(test_hard_link(root, false), "the test can't make a hard link") && ok;
    // Git only knows whether a file can be executed, and the other permissions are its owner's.
    ok_mode = ok_mode && chmod(formatted("%s/docs/a.md", root), 0640) == 0;
    // Somebody ignores what is at the new places.
    file_write(formatted("%s/.git/info/exclude", root), slice_of("/src/buster/\nsamples\n"), 0644);
    ok = test_expect(apply(root, &map, &(Left){ 0 }) == 3u, "apply names other things than one mention and two samples") && ok;
    struct stat modes[2];
    ok_mode = ok_mode && stat(formatted("%s/run.sh", root), &modes[0]) == 0 && stat(formatted("%s/docs/a.md", root), &modes[1]) == 0;
    ok = test_expect(ok_mode && (modes[0].st_mode & 0777u) == 0755u && (modes[1].st_mode & 0777u) == 0640u, "a file that changes has other permissions") && ok;
    ok = test_expect(test_hard_link(root, true), "a text is changed through a hard link") && ok;
    ok = test_same(root, test_after, sizeof(test_after) / sizeof(test_after[0])) && ok;
    ok = test_expect(check(root, &map), "check fails on the moved files") && ok;
    ok = test_expect(git(root, "status", "--porcelain", "--untracked-files=all")[0] != 0 && git(root, "diff", "--name-only")[0] == 0, "apply leaves something out of the index") && ok;
    file_write(formatted("%s/.git/info/exclude", root), slice_of(""), 0644);
    // By hand, main then changes a line that the map changed too, and adds the map.
    const Sample by_hand[] = {
        { BUSTER_RESTRUCTURE_MAP, test_map },
        { "src/buster/linker/gc.c", "#include <buster/lane.c>\n" },
        { "src/buster/tools/ci/b.h", "// src/buster/tools/ci/a.c, and more by hand\n" },
    };
    test_write(root, by_hand, sizeof(by_hand) / sizeof(by_hand[0]));
    test_commit(root, "the move");
    git(root, "tag", "moved");
    ok = test_expect(apply(root, &map, &(Left){ 0 }) == 0u && git(root, "status", "--porcelain")[0] == 0, "apply changes something the second time") && ok;

    // A branch from before the move, with a changed file, a new one, and one that has no place.
    git(root, "checkout", "--quiet", "topic");
    const Sample topic[] = {
        { "src/buster/compiler/foreign_new.c", "#include \"foreign_gc.c\"\n" },
        { "src/buster/compiler/lane.c", "int lane;\nint other; // foreign_new.c\n" },
        { "tests/wavefront/values/two.c", "const char* two = \"buster-wf-cc\";\n" },
        { "docs/new.md", "Some of it is in `tools/wavefront/`.\n" },
    };
    const Sample merged[] = {
        { "src/buster/linker/new.c", "#include \"gc.c\"\n" },
        { "src/buster/lane.c", "int lane;\nint other; // linker/new.c\n" },
        { "src/samples/compiler/values/two.c", "const char* two = \"buster-wf-cc\";\n" },
        { "src/buster/linker/gc.c", "#include <buster/lane.c>\n" },
        { "src/buster/tools/ci/b.h", "// src/buster/tools/ci/a.c, and more by hand\n" },
    };
    test_write(root, topic, sizeof(topic) / sizeof(topic[0]));
    test_commit(root, "topic");
    git(root, "branch", "conflict");
    ok = test_refusals(root, "moved") && ok;
    // Another guide has the same mention, but not from this branch.
    size_t named = 0u;
    ok = test_expect(merge(root, "moved", &(Pairs){ 0 }, &named), "a merge without a conflict has one") && ok;
    ok = test_expect(named == 2u, "a merge names other things than the mention and the sample that the branch has brought") && ok;
    ok = test_same(root, merged, sizeof(merged) / sizeof(merged[0])) && ok;
    ok = test_expect(check(root, &map) && git(root, "status", "--porcelain", "--untracked-files=all")[0] == 0, "the merge left something behind") && ok;
    ok = test_expect(strcmp(git(root, "rev-parse", "HEAD^2"), git(root, "rev-parse", "moved")) == 0 && strcmp(git(root, "rev-parse", "HEAD^1"), git(root, "rev-parse", "conflict")) == 0, "the merge has other parents") && ok;

    // The same with a line that both have changed.
    git(root, "checkout", "--quiet", "conflict");
    file_write(formatted("%s/tools/ci/b.h", root), slice_of("// tools/ci/a.c, and the branch's words\n"), 0644);
    test_commit(root, "conflict");
    ok = test_expect(!merge(root, "moved", &(Pairs){ 0 }, &named), "a merge with a conflict has none") && ok;
    ok = test_expect(strcmp(git(root, "diff", "--name-only", "--diff-filter=U"), "src/buster/tools/ci/b.h") == 0, "the conflict isn't in the index") && ok;
    file_write(formatted("%s/src/buster/tools/ci/b.h", root), slice_of("// both\n"), 0644);
    test_commit(root, "resolved");
    ok = test_expect(strcmp(git(root, "rev-parse", "HEAD^2"), git(root, "rev-parse", "moved")) == 0, "the resolved merge has another parent") && ok;

    // A branch that has merged another one from before the move, as main did too. So the two have two commits in common, neither of them in the other, and
    // the branch has gone on from both: whichever of the two alone is the start, a change that both sides have would look like a conflict.
    git(root, "checkout", "--quiet", "--detach", "topic~1");
    file_write(formatted("%s/src/buster/compiler/lane.c", root), slice_of("int lane;\nint shared;\n"), 0644);
    test_commit(root, "shared");
    git(root, "tag", "shared");
    git(root, "checkout", "--quiet", "--detach", "topic~1");
    file_write(formatted("%s/docs/early.md", root), slice_of("Early.\n"), 0644);
    test_commit(root, "main before the move");
    git(root, "tag", "early");
    git(root, "merge", "--quiet", "--no-edit", "shared");
    (void)apply(root, &map, &(Left){ 0 });
    file_write(formatted("%s/%s", root, BUSTER_RESTRUCTURE_MAP), slice_of(test_map), 0644);
    test_commit(root, "the move with a branch in it");
    git(root, "tag", "crossed");
    git(root, "checkout", "--quiet", "--detach", "shared");
    git(root, "merge", "--quiet", "--no-edit", "early");
    file_write(formatted("%s/src/buster/compiler/lane.c", root), slice_of("int lane;\nint shared = 1;\n"), 0644);
    file_write(formatted("%s/docs/early.md", root), slice_of("Early, and more.\n"), 0644);
    test_commit(root, "the branch goes on");
    const Sample crossed[] = {
        { "src/buster/lane.c", "int lane;\nint shared = 1;\n" },
        { "docs/early.md", "Early, and more.\n" },
    };
    ok = test_expect(merge(root, "crossed", &(Pairs){ 0 }, &named), "a merge from two starts has a conflict") && ok;
    ok = test_same(root, crossed, sizeof(crossed) / sizeof(crossed[0])) && ok;
    ok = test_expect(check(root, &map), "the merge from two starts left something behind") && ok;

    // The same from three starts: a third branch that both have, beside the two.
    git(root, "checkout", "--quiet", "--detach", "topic~1");
    file_write(formatted("%s/docs/third.md", root), slice_of("Third.\n"), 0644);
    test_commit(root, "third");
    git(root, "tag", "third");
    git(root, "checkout", "--quiet", "--detach", "early");
    git(root, "merge", "--quiet", "--no-edit", "shared");
    git(root, "merge", "--quiet", "--no-edit", "third");
    (void)apply(root, &map, &(Left){ 0 });
    file_write(formatted("%s/%s", root, BUSTER_RESTRUCTURE_MAP), slice_of(test_map), 0644);
    test_commit(root, "the move with two branches in it");
    git(root, "tag", "three");
    git(root, "checkout", "--quiet", "--detach", "third");
    git(root, "merge", "--quiet", "--no-edit", "shared");
    git(root, "merge", "--quiet", "--no-edit", "early");
    file_write(formatted("%s/src/buster/compiler/lane.c", root), slice_of("int lane;\nint shared = 3;\n"), 0644);
    file_write(formatted("%s/docs/early.md", root), slice_of("Early, and more.\n"), 0644);
    file_write(formatted("%s/docs/third.md", root), slice_of("Third, and more.\n"), 0644);
    test_commit(root, "the branch goes on from three");
    const Sample three[] = {
        { "src/buster/lane.c", "int lane;\nint shared = 3;\n" },
        { "docs/early.md", "Early, and more.\n" },
        { "docs/third.md", "Third, and more.\n" },
    };
    ok = test_expect(strchr(git(root, "merge-base", "--all", "HEAD", "three"), '\n') != NULL && strchr(strchr(git(root, "merge-base", "--all", "HEAD", "three"), '\n') + 1, '\n') != NULL, "the test has fewer than three starts") && ok;
    ok = test_expect(merge(root, "three", &(Pairs){ 0 }, &named), "a merge from three starts has a conflict") && ok;
    ok = test_same(root, three, sizeof(three) / sizeof(three[0])) && ok;

    // Two starts that conflict with each other, which both sides have resolved in the same way. git's markers are in what the two have started from, and in
    // nothing that comes out of it.
    git(root, "checkout", "--quiet", "--detach", "topic~1");
    file_write(formatted("%s/src/buster/compiler/lane.c", root), slice_of("int lane;\nint shared = 4;\n"), 0644);
    test_commit(root, "another shared");
    git(root, "tag", "other");
    static const char* const sides[] = { "shared", "other" };
    for (size_t i = 0u; i < 2u; i += 1u)
    {
        Text conflict;
        git(root, "checkout", "--quiet", "--detach", (char*)sides[i]);
        ok = test_expect(git_status(root, &conflict, "merge", "--quiet", "--no-edit", (char*)sides[1u - i]) == 1, "the two starts of the test don't conflict") && ok;
        file_write(formatted("%s/src/buster/compiler/lane.c", root), slice_of("int lane;\nint shared = 5;\n"), 0644);
        test_commit(root, "both resolved");
        git(root, "tag", i == 0u ? "resolved-main" : "resolved-branch");
    }
    git(root, "checkout", "--quiet", "--detach", "resolved-main");
    (void)apply(root, &map, &(Left){ 0 });
    file_write(formatted("%s/%s", root, BUSTER_RESTRUCTURE_MAP), slice_of(test_map), 0644);
    test_commit(root, "the move with the conflict's resolution in it");
    git(root, "tag", "disputed");
    git(root, "checkout", "--quiet", "--detach", "resolved-branch");
    file_write(formatted("%s/tools/ci/b.h", root), slice_of("// tools/ci/a.c, and the branch's words\n"), 0644);
    test_commit(root, "the branch goes on from a conflict");
    const Sample disputed[] = {
        { "src/buster/lane.c", "int lane;\nint shared = 5;\n" },
        { "src/buster/tools/ci/b.h", "// src/buster/tools/ci/a.c, and the branch's words\n" },
    };
    ok = test_expect(merge(root, "disputed", &(Pairs){ 0 }, &named), "a merge from two starts that conflict with each other has a conflict") && ok;
    ok = test_same(root, disputed, sizeof(disputed) / sizeof(disputed[0])) && ok;
    ok = test_expect(git(root, "status", "--porcelain", "--untracked-files=all")[0] == 0, "the merge from two starts that conflict left something behind") && ok;

    // A file that the map has no place for.
    file_write(formatted("%s/tools/wavefront/wf_new.c", root), slice_of("int new;\n"), 0644);
    test_commit(root, "undecided");
    ok = test_expect(!check(root, &map), "check passes on a file without a place") && ok;
    char* const second = formatted("%s/names", root);
    make_directories(formatted("%s/", second));
    ok = self_test_staged() && ok;
    ok = self_test_names(second) && ok;
    char* const third = formatted("%s/lists", root);
    make_directories(formatted("%s/", third));
    ok = self_test_lists(third) && ok;
    git_checked(root, (Slice){ 0 }, (char*[]){ "worktree", "prune", NULL });
    if (strstr(root, "/restructure-test-") != NULL && fork() == 0)
    {
        execlp("rm", "rm", "-rf", root, (char*)NULL);
        _exit(127);
    }
    int status = 0;
    ok = test_expect(wait(&status) > 0 && status == 0, "the test's directory stays") && ok;
    printf("restructure --self-test: %s (exact places, patterns, one without a place; paths, includes, names, words, a text that keeps them, links to commits and to other repositories, samples; wrapping; a second run; a merge without "
           "a conflict, one with one, and some from two and three starts; definitions: the move, the account with planted faults, branches over it, refusals, stages; two lists, one after the other, and a branch that is older than a file of theirs)\n",
           ok ? "PASS" : "FAIL");
    return ok;
}

// ---------------------------------------------------------------------------
// main
// ---------------------------------------------------------------------------

// Reads a text of the tree, or the file that an option names.
static bool read_beside(const char* root, const char* option, const char* const* places, size_t count, Text* text)
{
    bool read = option != NULL && file_read(option, text);
    for (size_t i = 0u; option == NULL && !read && i < count; i += 1u)
    {
        read = file_read(formatted("%s/%s", root, places[i]), text);
    }
    return read;
}

int main(int argc, char** argv)
{
    static const char* const commands[] = { "apply", "check", "merge", "account", "cut", "--self-test" };
    enum
    {
        COMMAND_APPLY,
        COMMAND_CHECK,
        COMMAND_MERGE,
        COMMAND_ACCOUNT,
        COMMAND_CUT,
        COMMAND_TEST,
        COMMANDS,
    };
    const char* map_name = NULL;
    const char* names_name = NULL;
    const char* words[5] = { 0 };
    size_t count = 0u;
    bool staged = false;
    bool good = true;
    Pairs places = { 0 };
    for (int i = 1; i < argc; i += 1)
    {
        const char* const value = i + 1 < argc ? argv[i + 1] : NULL;
        const bool map_option = strcmp(argv[i], "--map") == 0;
        const bool names_option = strcmp(argv[i], "--names") == 0;
        const bool place_option = strcmp(argv[i], "--place") == 0;
        if (map_option || names_option || place_option)
        {
            const char* const equal = value != NULL ? strchr(value, '=') : NULL;
            good = good && value != NULL && (!place_option || equal != NULL);
            map_name = map_option ? value : map_name;
            names_name = names_option ? value : names_name;
            if (good && place_option)
            {
                pairs_add(&places, slice_first(slice_of(value), (size_t)(equal - value)), slice_of(equal + 1));
            }
            i += 1;
        }
        else if (strcmp(argv[i], "--staged") == 0)
        {
            staged = true;
        }
        else
        {
            good = good && count < sizeof(words) / sizeof(words[0]);
            words[good ? count : 0u] = argv[i];
            count += 1u;
        }
    }
    int command = COMMANDS;
    for (int i = 0; good && count != 0u && i < COMMANDS; i += 1)
    {
        command = strcmp(words[0], commands[i]) == 0 ? i : command;
    }
    const size_t least[COMMANDS + 1] = { 1u, 1u, 2u, 5u, 2u, 1u, 0u };
    const size_t most[COMMANDS + 1] = { 2u, 2u, 2u, 5u, 2u, 1u, 0u };
    good = good && command != COMMANDS && count >= least[command] && count <= most[command] && (!staged || command == COMMAND_APPLY);
    int status = 2;
    if (!good)
    {
        fprintf(stderr, "usage: restructure [--map FILE] [--names FILE] [--place NAME=FILE]... apply [--staged] [ROOT] | check [ROOT] | merge COMMIT\n"
                        "       restructure [--names FILE] account OLD-ROOT OLD-LIST NEW-ROOT NEW-LIST\n"
                        "       restructure [--names FILE] cut FILE | --self-test\n");
    }
    else if (command == COMMAND_TEST)
    {
        status = self_test() ? 0 : 1;
    }
    else if (command == COMMAND_MERGE)
    {
        size_t named = 0u;
        status = merge(git(".", "rev-parse", "--show-toplevel"), words[1], &places, &named) ? 0 : 1;
    }
    else
    {
        const char* const root = command == COMMAND_ACCOUNT ? words[3] : command != COMMAND_CUT && words[1] != NULL ? words[1] : ".";
        // The map moves with the rest.
        const char* const map_places[] = { BUSTER_RESTRUCTURE_MAP, "tools/ci/restructure.map" };
        Text map_text = { 0 };
        if (!read_beside(root, map_name, map_places, 2u, &map_text) && (command == COMMAND_APPLY || command == COMMAND_CHECK))
        {
            die("can't read the map");
        }
        // Those that the tree has, or the one that an option names.
        Names lists[BUSTER_RESTRUCTURE_LISTS] = { 0 };
        const char* paths[BUSTER_RESTRUCTURE_LISTS] = { 0 };
        size_t list_count = 0u;
        for (size_t i = 0u; i < (names_name != NULL ? 1u : BUSTER_RESTRUCTURE_LISTS); i += 1u)
        {
            Text text = { 0 };
            const char* const path = names_name != NULL ? names_name : restructure_lists[i];
            if (read_beside(root, names_name, &restructure_lists[i], 1u, &text))
            {
                lists[list_count] = names_read((Slice){ text.bytes, text.length }, path);
                lists[list_count].places = places;
                paths[list_count] = names_name != NULL ? NULL : path;
                list_count += 1u;
            }
        }
        if (list_count == 0u && (names_name != NULL || staged || command == COMMAND_ACCOUNT))
        {
            die("can't read %s", names_name != NULL ? names_name : BUSTER_RESTRUCTURE_NAMES);
        }
        const Map map = map_read((Slice){ map_text.bytes, map_text.length }, map_name != NULL ? map_name : "restructure.map");
        if (command == COMMAND_ACCOUNT)
        {
            // Of the last move that the new tree has made.
            size_t last = 0u;
            for (size_t i = 0u; i < list_count; i += 1u)
            {
                last = lists[i].staged ? last : i;
            }
            status = account(&lists[last], words[1], words[2], words[3], words[4]) ? 0 : 1;
        }
        else if (command == COMMAND_CUT)
        {
            const Meanings* meanings = NULL;
            for (size_t i = 0u; i < list_count; i += 1u)
            {
                for (size_t s = 0u; s < lists[i].section_count; s += 1u)
                {
                    meanings = slice_ends(slice_of(words[1]), lists[i].sections[s].file) ? &lists[i].sections[s].meanings : meanings;
                }
            }
            status = print_cut(words[1], meanings) ? 0 : 1;
        }
        else if (command == COMMAND_CHECK)
        {
            const bool files = check(root, &map);
            size_t left = 0u;
            size_t waiting = 0u;
            for (size_t i = 0u; i < list_count; i += 1u)
            {
                left += check_names(root, &lists[i]);
                waiting += lists[i].staged ? 1u : 0u;
            }
            printf("restructure: %zu definitions in files that they have left%s\n", left, waiting != 0u ? formatted(". %zu of %zu lists of names not in force yet", waiting, list_count) : "");
            status = files && left == 0u ? 0 : 1;
        }
        else
        {
            (void)apply(root, &map, &(Left){ 0 });
            status = 0;
            for (size_t i = 0u; status == 0 && i < list_count; i += 1u)
            {
                const bool moves = (!lists[i].staged || staged) && !later_moved(root, lists, list_count, i);
                status = moves && apply_names(root, &lists[i], paths[i], &(Learned){ 0 }) != 0u ? 2 : 0;
            }
        }
    }
    return status;
}
