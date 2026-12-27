// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Moves and renames what is in a repository by a map that is committed with it (#6269, docs/structure.md, "How files move";
// docs/commands/restructure.md):
//
//   restructure [--map FILE] apply [ROOT]    moves the tracked files and writes the new names into the texts, in the working
//                                            tree and in the index
//   restructure [--map FILE] check [ROOT]    fails on a tracked file in a place that the map has left
//   restructure merge COMMIT                 merges COMMIT, which has the move, into a branch that is from before it
//   restructure --self-test                  small repositories, with one of each case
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
// commands and rows of a table in a comment.
//
// `apply` changes nothing before it has seen that all can go well: each tracked file is there, and at each new place there is nothing, whether Git
// knows it, ignores it or not, and no directory above a file is a link. The same holds for `merge`. It names each mention of a directory that has no name of its own any more, and each sample that keeps old names, and leaves them. `merge` names those alone that the
// branch has brought.
//
// `merge` exists because a plain merge has a conflict wherever main edited a line by hand that the map also changes. It moves
// the branch and the commit that it started from, each by itself, and merges with these two: so only what the branch itself
// has changed meets main. The result is an ordinary merge, and an ordinary conflict where there is one.
//
// Exit status: 0 done, 1 when `check` or the self-test finds something or `merge` leaves conflicts, 2 on a wrong use or a
// command that fails.
//
// Layout: Text and Slice; git; Map; Tree (the tracked files and their moves); Rewrite (runs of a path's characters, includes,
// lines, wrapping); apply; check; merge; the self-test; main. It stands alone, so that a branch can take it out of main by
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

// Works out all moves, and ends the program when two files would have one place. A file that has none stays, with a message.
static Tree tree_read(const char* root, const Map* map)
{
    Tree tree = { 0 };
    tree_list(&tree, root);
    size_t at = 0u;
    for (Slice path; tree_next(&tree, &at, &path);)
    {
        char* place = map_place(map, path);
        if (place != NULL && strcmp(place, "?") == 0)
        {
            fprintf(stderr, "restructure: %s can't stay where it is, and the map has no place for it (docs/structure.md): move it by hand\n", path.bytes);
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

// The mentions of old directories that stay. `merge` first learns those of the commit that the branch started from: main has them too, or has
// corrected them, and only what the branch brings is for its author.
typedef struct Left Left;
struct Left
{
    Pairs known; // a file and the line, and the mention
    bool learns;
    size_t count;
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
    const Tree tree = tree_read(root, map);
    check_places(root, &tree);
    size_t texts = 0u;
    left->count = 0u;
    Text touched = { 0 };
    for (size_t i = 0u; i < tree.files.count; i += 1u)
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
// merge
// ---------------------------------------------------------------------------

#define BUSTER_RESTRUCTURE_MAP "src/buster/tools/ci/restructure.map"

// A commit with the files of `commit` where the map puts them.
static char* moved_commit(const char* root, const Map* map, const char* commit, const char* parent, Left* left)
{
    char* directory = formatted("%s/restructure-XXXXXX", getenv("TMPDIR") != NULL ? getenv("TMPDIR") : "/tmp");
    if (mkdtemp(directory) == NULL)
    {
        die("can't make %s", directory);
    }
    git(root, "worktree", "add", "--quiet", "--detach", directory, (char*)commit);
    (void)apply(directory, map, left);
    char* tree = git(directory, "write-tree");
    char* moved = git(root, "commit-tree", tree, "-p", (char*)parent, "-m", formatted("%s with its files moved", commit));
    git(root, "worktree", "remove", "--force", directory);
    return moved;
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
    file_write(message, slice_of(formatted("Merge %s, with this branch's files moved to their new places\n", target)), 0644);
}

// Returns whether the merge has no conflict and is committed. `named` gets the number of mentions that the branch's author has to look at.
static bool merge(const char* root, const char* target, size_t* named)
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
    if (git(root, "ls-tree", "--name-only", "HEAD", BUSTER_RESTRUCTURE_MAP)[0] != 0)
    {
        die("this branch has the move already: use git merge");
    }
    char* base = git(root, "merge-base", "HEAD", (char*)target);
    printf("restructure: moving the files of the commit that the branch started from, %.12s\n", base);
    Left left = { .learns = true };
    char* moved_base = moved_commit(root, &map, base, base, &left);
    left.learns = false;
    printf("restructure: moving the files of the branch\n");
    char* moved_head = moved_commit(root, &map, git(root, "rev-parse", "HEAD"), moved_base, &left);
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
            (void)freopen("/dev/null", "w", stderr);
            (void)(target != NULL ? merge(root, target, &named) : apply(root, &map, &(Left){ 0 }) != 0u);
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
            (void)freopen("/dev/null", "w", stderr);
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
    ok = test_expect(apply(root, &map, &(Left){ 0 }) == 2u && git(root, "status", "--porcelain")[0] == 0, "apply changes something the second time") && ok;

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
    ok = test_expect(merge(root, "moved", &named), "a merge without a conflict has one") && ok;
    ok = test_expect(named == 2u, "a merge names other things than the mention and the sample that the branch has brought") && ok;
    ok = test_same(root, merged, sizeof(merged) / sizeof(merged[0])) && ok;
    ok = test_expect(check(root, &map) && git(root, "status", "--porcelain", "--untracked-files=all")[0] == 0, "the merge left something behind") && ok;
    ok = test_expect(strcmp(git(root, "rev-parse", "HEAD^2"), git(root, "rev-parse", "moved")) == 0 && strcmp(git(root, "rev-parse", "HEAD^1"), git(root, "rev-parse", "conflict")) == 0, "the merge has other parents") && ok;

    // The same with a line that both have changed.
    git(root, "checkout", "--quiet", "conflict");
    file_write(formatted("%s/tools/ci/b.h", root), slice_of("// tools/ci/a.c, and the branch's words\n"), 0644);
    test_commit(root, "conflict");
    ok = test_expect(!merge(root, "moved", &named), "a merge with a conflict has none") && ok;
    ok = test_expect(strcmp(git(root, "diff", "--name-only", "--diff-filter=U"), "src/buster/tools/ci/b.h") == 0, "the conflict isn't in the index") && ok;
    file_write(formatted("%s/src/buster/tools/ci/b.h", root), slice_of("// both\n"), 0644);
    test_commit(root, "resolved");
    ok = test_expect(strcmp(git(root, "rev-parse", "HEAD^2"), git(root, "rev-parse", "moved")) == 0, "the resolved merge has another parent") && ok;

    // A file that the map has no place for.
    file_write(formatted("%s/tools/wavefront/wf_new.c", root), slice_of("int new;\n"), 0644);
    test_commit(root, "undecided");
    ok = test_expect(!check(root, &map), "check passes on a file without a place") && ok;
    git_checked(root, (Slice){ 0 }, (char*[]){ "worktree", "prune", NULL });
    if (strstr(root, "/restructure-test-") != NULL && fork() == 0)
    {
        execlp("rm", "rm", "-rf", root, (char*)NULL);
        _exit(127);
    }
    int status = 0;
    ok = test_expect(wait(&status) > 0 && status == 0, "the test's directory stays") && ok;
    printf("restructure --self-test: %s (exact places, patterns, one without a place; paths, includes, names, words, a text that keeps them, links to commits and to other repositories, samples; wrapping; a second run; a merge without "
           "a conflict and one with one)\n",
           ok ? "PASS" : "FAIL");
    return ok;
}

// ---------------------------------------------------------------------------
// main
// ---------------------------------------------------------------------------

int main(int argc, char** argv)
{
    const char* map_name = NULL;
    int at = 1;
    if (argc > 2 && strcmp(argv[1], "--map") == 0)
    {
        map_name = argv[2];
        at = 3;
    }
    const char* command = at < argc ? argv[at] : "";
    const char* argument = at + 1 < argc ? argv[at + 1] : NULL;
    const bool applies = strcmp(command, "apply") == 0;
    const bool checks = strcmp(command, "check") == 0;
    int status = 2;
    if (at + 2 >= argc && strcmp(command, "--self-test") == 0 && argument == NULL)
    {
        status = self_test() ? 0 : 1;
    }
    else if (at + 2 >= argc && (applies || checks))
    {
        const char* root = argument != NULL ? argument : ".";
        // The map moves with the rest.
        const char* const places[] = { BUSTER_RESTRUCTURE_MAP, "tools/ci/restructure.map" };
        Text text = { 0 };
        bool read = map_name != NULL && file_read(map_name, &text);
        for (size_t i = 0u; map_name == NULL && !read && i < sizeof(places) / sizeof(places[0]); i += 1u)
        {
            read = file_read(formatted("%s/%s", root, places[i]), &text);
        }
        if (!read)
        {
            die("can't read the map");
        }
        const Map map = map_read((Slice){ text.bytes, text.length }, map_name != NULL ? map_name : "restructure.map");
        if (applies)
        {
            (void)apply(root, &map, &(Left){ 0 });
        }
        status = applies || check(root, &map) ? 0 : 1;
    }
    else if (at + 2 >= argc && strcmp(command, "merge") == 0 && argument != NULL)
    {
        size_t named = 0u;
        status = merge(git(".", "rev-parse", "--show-toplevel"), argument, &named) ? 0 : 1;
    }
    else
    {
        fprintf(stderr, "usage: restructure [--map FILE] apply|check [ROOT] | merge COMMIT | --self-test\n");
    }
    return status;
}
