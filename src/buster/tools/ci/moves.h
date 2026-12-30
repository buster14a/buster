// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Whether a candidate moves code, so that its receipt has to show what docs/structure.md, "The move", asks for. changes.c asks it for the queue's first job,
// receipt.c for the one that qualifies, and queue-facts.c for the planner, and all have to get the same answer:
//
//   the candidate changes the map (restructure.map)                                         a receipt
//   a list of names (restructure*.names) comes into force: it loses its line `staged`       a receipt
//   a list in force changes, or goes                                                        a receipt, but for the next two
//   only its comments and empty lines change                                                none
//   it only says where names go that nothing in the base has                                none
//   a list that isn't in force is new, changes or goes                                      none
//   a list can't be read, in the base or in the candidate                                   a receipt
//
// Places for new names ask for none because `restructure check` wants such a line whenever a file that a move has divided gets a definition that the list
// doesn't know. It moves nothing.
//
// The base is a commit, and the candidate a working tree of the same repository, a commit or a tree. The queue asks about main and what merging gives, so
// that is the pair for everybody: the commit that a branch started from can have other names than main has by now. CI tooling outside the compile path.
#pragma once

#include <ctype.h>
#include <glob.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define BUSTER_MOVES_DIRECTORY "src/buster/tools/ci/"
#define BUSTER_MOVES_MAP BUSTER_MOVES_DIRECTORY "restructure.map"

typedef struct MovesTexts MovesTexts;
struct MovesTexts
{
    char** items;
    uint32_t count;
};

__attribute__((format(printf, 1, 2))) static char* moves_text(const char* format, ...)
{
    char* text = NULL;
    va_list arguments;
    va_start(arguments, format);
    if (vasprintf(&text, format, arguments) < 0)
    {
        fputs("moves: out of memory\n", stderr);
        exit(2);
    }
    va_end(arguments);
    return text;
}

static void moves_add(MovesTexts* texts, char* text)
{
    char** const items = realloc(texts->items, (texts->count + 1u) * sizeof(char*));
    if (items == NULL)
    {
        fputs("moves: out of memory\n", stderr);
        exit(2);
    }
    items[texts->count] = text;
    texts->items = items;
    texts->count += 1u;
}

// All of a stream, or NULL if it can't be read or has a zero byte.
static char* moves_all(FILE* stream)
{
    char* text = NULL;
    size_t length = 0u;
    size_t capacity = 0u;
    size_t got = 1u;
    while (stream != NULL && got != 0u)
    {
        if (length + 1u >= capacity)
        {
            capacity = capacity * 2u + 4096u;
            text = realloc(text, capacity);
            if (text == NULL)
            {
                fputs("moves: out of memory\n", stderr);
                exit(2);
            }
        }
        got = fread(text + length, 1u, capacity - length - 1u, stream);
        length += got;
    }
    const bool good = stream != NULL && ferror(stream) == 0 && memchr(text, 0, length) == NULL;
    if (good)
    {
        text[length] = 0;
    }
    return good ? text : NULL;
}

// What a git command prints, or NULL if it fails with a status above MOST.
static char* moves_git(const char* root, int most, const char* arguments)
{
    fflush(NULL);
    FILE* const pipe = popen(moves_text("git -C '%s' %s 2> /dev/null", root, arguments), "r");
    char* const text = moves_all(pipe);
    const int status = pipe != NULL ? pclose(pipe) : -1;
    return WIFEXITED(status) && WEXITSTATUS(status) <= most ? text : NULL;
}

static char* moves_file(const char* path)
{
    struct stat status;
    FILE* const file = lstat(path, &status) == 0 && S_ISREG(status.st_mode) ? fopen(path, "r") : NULL;
    char* const text = moves_all(file);
    if (file != NULL)
    {
        fclose(file);
    }
    return text;
}

// A file of a commit, or NULL. A link is none.
static char* moves_blob(const char* root, const char* commit, const char* path)
{
    const char* const entry = moves_git(root, 0, moves_text("ls-tree '%s' '%s'", commit, path));
    return entry != NULL && strncmp(entry, "100", 3u) == 0 ? moves_git(root, 0, moves_text("cat-file blob '%s:%s'", commit, path)) : NULL;
}

static bool moves_has(const MovesTexts* texts, const char* wanted)
{
    bool has = false;
    for (uint32_t i = 0u; i < texts->count && !has; i += 1u)
    {
        has = strcmp(texts->items[i], wanted) == 0;
    }
    return has;
}

// What a list says, a text for each thing: the pattern of a line that says where names go, with its file and the old file that it is about, and every other line
// as it is. Comments and empty lines say nothing. `staged` gets whether the list is out of force: a line with that word alone says so, anywhere in front of the first
// `file`, as `restructure` reads it (moves_staged_cases, below).
static MovesTexts moves_said(const char* list, bool* staged)
{
    MovesTexts said = { 0 };
    bool files = false;
    char* const copy = moves_text("%s", list);
    const char* about = "";
    *staged = false;
    for (char* line = copy; line != NULL;)
    {
        char* const end = strchr(line, '\n');
        if (end != NULL)
        {
            *end = 0;
        }
        char* const start = line + strspn(line, " \t");
        char* const whole = moves_text("%s", start);
        char* rest = NULL;
        const char* const word = line[0] == '|' ? "|" : strtok_r(start, " \t", &rest);
        if (word == NULL || word[0] == '#')
        {
            // It says nothing.
        }
        else if (strcmp(word, "staged") == 0 && !files && strtok_r(NULL, " \t", &rest) == NULL)
        {
            *staged = true;
        }
        else if (strcmp(word, "to") == 0 || strcmp(word, "in") == 0 || strcmp(word, "state") == 0)
        {
            const char* const file = strtok_r(NULL, " \t", &rest);
            for (const char* pattern = strtok_r(NULL, " \t", &rest); pattern != NULL; pattern = strtok_r(NULL, " \t", &rest))
            {
                moves_add(&said, moves_text("%s %s %s %s", pattern, word, file, about));
            }
        }
        else
        {
            files = files || strcmp(word, "file") == 0;
            about = strcmp(word, "file") == 0 || strcmp(word, "new") == 0 ? whole : about;
            // The space in front keeps it apart from a pattern.
            moves_add(&said, moves_text(" %s", whole));
        }
        line = end != NULL ? end + 1 : NULL;
    }
    return said;
}

// Whether no word of the base's sources fits a pattern, in which each * stands for any characters.
static bool moves_is_new(const char* root, const char* base, const char* pattern)
{
    char* expression = moves_text("%s", "");
    bool plain = true;
    for (const char* at = pattern; *at != 0 && *at != ' '; at += 1)
    {
        plain = plain && (isalnum((unsigned char)*at) || *at == '_' || *at == '*');
        expression = *at == '*' ? moves_text("%s[A-Za-z0-9_]*", expression) : moves_text("%s%c", expression, *at);
    }
    // git says with 1 that there is none.
    const char* const found = plain ? moves_git(root, 1, moves_text("grep -lwE -e '%s' '%s' -- '*.c' '*.h' ':!src/samples'", expression, base)) : NULL;
    return found != NULL && found[0] == 0;
}

// What a list in force says otherwise than in the base, or NULL. It may say more about names that the base doesn't have.
static const char* moves_differ(const char* root, const char* base, const MovesTexts* old, const MovesTexts* new)
{
    const char* differs = NULL;
    uint32_t next = 0u;
    for (uint32_t i = 0u; i < new->count && differs == NULL; i += 1u)
    {
        const bool same = next < old->count && strcmp(old->items[next], new->items[i]) == 0;
        next += same ? 1u : 0u;
        differs = same || (new->items[i][0] != ' ' && moves_is_new(root, base, new->items[i])) ? NULL : new->items[i];
    }
    return differs != NULL ? differs : next < old->count ? old->items[next] : NULL;
}

// Whether a path is a list's. `odd` gets whether it is one whose name has other characters than a list's: that name goes into no command.
static bool moves_is_list(const char* path, bool* odd)
{
    const char* const start = path[0] == '"' ? path + 1 : path; // git quotes a name that has odd ones
    const bool begins = strncmp(start, BUSTER_MOVES_DIRECTORY "restructure", strlen(BUSTER_MOVES_DIRECTORY "restructure")) == 0;
    const bool list = begins && strstr(start, ".names") != NULL;
    const size_t length = strlen(path);
    const bool plain = strspn(path, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._-/") == length;
    *odd = *odd || (list && !plain);
    return list && plain && length > 6u && strcmp(path + length - 6u, ".names") == 0;
}

// The lists of names that a commit has, or NULL if it can't be read.
static char* moves_listed(const char* root, const char* commit)
{
    return moves_git(root, 0, moves_text("ls-tree --name-only '%s' " BUSTER_MOVES_DIRECTORY, commit));
}

// Why a candidate needs a receipt, or NULL if it needs none. ROOT is a repository, BASE the commit that the candidate starts from, and CANDIDATE a commit or a
// tree, or NULL for the working tree in ROOT. FILES are the paths that it changes, a line each.
static const char* moves_need(const char* root, const char* base, const char* candidate, const char* files)
{
    const char* need = NULL;
    MovesTexts changed = { 0 };
    char* rest = NULL;
    for (char* path = strtok_r(moves_text("%s", files), "\n", &rest); path != NULL; path = strtok_r(NULL, "\n", &rest))
    {
        moves_add(&changed, path);
    }
    if (moves_has(&changed, BUSTER_MOVES_MAP))
    {
        need = "it changes " BUSTER_MOVES_MAP;
    }
    // The lists of both, whether they are among the changed files or not.
    MovesTexts paths = { 0 };
    bool odd = false;
    char* const listed = need == NULL ? moves_listed(root, base) : NULL;
    if (need == NULL && listed == NULL)
    {
        need = "the base's lists of names can't be read";
    }
    for (char* path = strtok_r(listed != NULL ? listed : moves_text("%s", ""), "\n", &rest); path != NULL; path = strtok_r(NULL, "\n", &rest))
    {
        if (moves_is_list(path, &odd))
        {
            moves_add(&paths, path);
        }
    }
    const uint32_t in_base = paths.count;
    char* named = need == NULL && candidate != NULL ? moves_listed(root, candidate) : NULL;
    glob_t here = { 0 };
    const int status = need == NULL && candidate == NULL ? glob(moves_text("%s/" BUSTER_MOVES_DIRECTORY "restructure*.names*", root), 0, NULL, &here) : GLOB_NOMATCH;
    if (need == NULL && ((candidate != NULL && named == NULL) || (status != 0 && status != GLOB_NOMATCH)))
    {
        need = "the candidate's lists of names can't be read";
    }
    for (size_t i = 0u; status == 0 && i < here.gl_pathc; i += 1u)
    {
        named = moves_text("%s%s\n", named != NULL ? named : "", here.gl_pathv[i] + strlen(root) + 1u);
    }
    globfree(&here);
    for (char* path = strtok_r(named != NULL ? named : moves_text("%s", ""), "\n", &rest); path != NULL; path = strtok_r(NULL, "\n", &rest))
    {
        if (moves_is_list(path, &odd) && !moves_has(&paths, path))
        {
            moves_add(&paths, path);
        }
    }
    need = need == NULL && odd ? "a list of names has a name that can't be read" : need;
    for (uint32_t i = 0u; i < paths.count && need == NULL; i += 1u)
    {
        const char* const path = paths.items[i];
        const char* const place = moves_text("%s/%s", root, path);
        struct stat there;
        // What isn't there says as little as a list that isn't in force.
        const char* const there_too = candidate != NULL ? moves_git(root, 0, moves_text("ls-tree --name-only '%s' '%s'", candidate, path)) : NULL;
        const bool stands = candidate != NULL ? there_too == NULL || there_too[0] != 0 : lstat(place, &there) == 0;
        const char* const old_text = i < in_base ? moves_blob(root, base, path) : "staged\n";
        const char* const new_text = !stands ? "staged\n" : candidate != NULL ? moves_blob(root, candidate, path) : moves_file(place);
        if (old_text == NULL || new_text == NULL)
        {
            need = moves_text("%s can't be read in %s", path, old_text == NULL ? "the base" : "the candidate");
        }
        else
        {
            bool old_staged = false;
            bool new_staged = false;
            const MovesTexts old = moves_said(old_text, &old_staged);
            const MovesTexts new = moves_said(new_text, &new_staged);
            const char* const differs = !old_staged && !new_staged ? moves_differ(root, base, &old, &new) : NULL;
            need = old_staged && !new_staged ? moves_text("%s comes into force", path)
                   : !old_staged && new_staged ? moves_text("%s goes out of force", path)
                   : differs != NULL ? moves_text("%s is in force and says something else: `%s`", path, differs + (differs[0] == ' ' ? 1 : 0)) : NULL;
        }
    }
    return need;
}

// ---------------------------------------------------------------------------
// Its cases, which the self-tests of both tools run through their own answer
// ---------------------------------------------------------------------------

typedef struct MovesCase MovesCase;
struct MovesCase
{
    const char* what;
    const char* command; // what the candidate changes, in the test's repository, and in `later '...'` what main changes after it has started
    const char* need;    // a part of the reason, or NULL if it needs no receipt
};

#define BUSTER_MOVES_FORCED BUSTER_MOVES_DIRECTORY "restructure.names"
#define BUSTER_MOVES_STAGED BUSTER_MOVES_DIRECTORY "restructure.next.names"

static const MovesCase moves_cases[] = {
    { "a change of the source alone", "echo 'int more;' >> src/buster/a.c", NULL },
    { "a change of the tool that moves", "echo '// more' >> " BUSTER_MOVES_DIRECTORY "restructure.c", NULL },
    { "a change of the map", "echo 'file a b' >> " BUSTER_MOVES_MAP, "it changes " BUSTER_MOVES_MAP },
    { "a new list that isn't in force", "printf 'staged\\nfile x\\n' > " BUSTER_MOVES_DIRECTORY "restructure.third.names", NULL },
    { "a new list that is in force at once", "printf 'file x\\n' > " BUSTER_MOVES_DIRECTORY "restructure.third.names", "restructure.third.names comes into force" },
    { "another place in a list that isn't in force", "sed -i 's/one_first/one_other/' " BUSTER_MOVES_STAGED, NULL },
    { "a list that isn't in force goes", "git rm -q " BUSTER_MOVES_STAGED, NULL },
    { "a list that comes into force, and nothing else", "sed -i '/^staged$/d' " BUSTER_MOVES_STAGED, "restructure.next.names comes into force" },
    { "one whose line `staged` becomes a comment", "sed -i 's/^staged$/# staged/' " BUSTER_MOVES_STAGED, "restructure.next.names comes into force" },
    { "one whose line `staged` moves behind the first file", "sed -i '/^staged$/d; $a staged' " BUSTER_MOVES_STAGED, "restructure.next.names comes into force" },
    { "a comment in a list in force", "sed -i 's/^# A comment/# Another one/; $a # The end' " BUSTER_MOVES_FORCED, NULL },
    { "an empty line and other blanks in one", "sed -i 's/^to /to   /; $a \\\\' " BUSTER_MOVES_FORCED, NULL },
    { "a place in one", "sed -i 's/one_first/one_step/' " BUSTER_MOVES_FORCED, "restructure.names is in force and says something else: `one_* to src/buster/one.c file src/buster/a.c`" },
    { "the file of a place in one", "sed -i 's,in src/buster/one.h,in src/buster/two.h,' " BUSTER_MOVES_FORCED, "says something else: `one_last in src/buster/two.h" },
    { "the first line of a new file in one", "sed -i 's/^| #pragma once/| #pragma twice/' " BUSTER_MOVES_FORCED, "says something else: `| #pragma twice`" },
    { "one more old file in one", "sed -i '$a file src/buster/b.c' " BUSTER_MOVES_FORCED, "says something else: `file src/buster/b.c`" },
    { "a line less in one", "sed -i '/^include /d' " BUSTER_MOVES_FORCED, "says something else: " },
    { "the last line less in one", "sed -i '$d' " BUSTER_MOVES_FORCED, "says something else: `| #pragma once`" },
    { "a list in force that goes", "git rm -q " BUSTER_MOVES_FORCED, "restructure.names goes out of force" },
    { "one that goes out of force", "sed -i '1i staged' " BUSTER_MOVES_FORCED, "restructure.names goes out of force" },
    { "a place for a new name in one, and the name", "sed -i 's/one_first/one_first NewKind/' " BUSTER_MOVES_FORCED " && echo 'typedef int NewKind;' >> src/buster/a.c", NULL },
    { "a place for new names by a pattern", "sed -i '/^file /a to src/buster/one.h new_*' " BUSTER_MOVES_FORCED, NULL },
    { "a place for a name that the base has", "sed -i 's/one_first/one_first other_name/' " BUSTER_MOVES_FORCED, "says something else: `other_name to src/buster/one.c" },
    // Main has moved since the branch started. What counts is main as it is, and what merging gives.
    { "a place for a new name that main gets meanwhile", "later 'echo \"int late_name;\" >> src/buster/a.c'; sed -i 's/one_first/one_first late_name/' " BUSTER_MOVES_FORCED, "says something else: `late_name to src/buster/one.c" },
    { "a place for a name that main loses meanwhile", "later 'sed -i \"s/, other_name//\" src/buster/a.c'; sed -i 's/one_first/one_first other_name/' " BUSTER_MOVES_FORCED, NULL },
    { "a list that says more on main meanwhile", "later 'sed -i \"s/one_last/one_last other_name/\" " BUSTER_MOVES_FORCED "'; echo 'int more;' >> src/buster/a.c", NULL },
    { "a list that main has forced meanwhile", "later 'sed -i /^staged$/d " BUSTER_MOVES_STAGED "'; echo 'int more;' >> src/buster/a.c", NULL },
    { "a pattern that fits a name of the base", "sed -i '/^file /a to src/buster/one.h other_*' " BUSTER_MOVES_FORCED, "says something else: `other_* to src/buster/one.h" },
    { "a pattern that fits everything", "sed -i '/^file /a to src/buster/one.h *' " BUSTER_MOVES_FORCED, "says something else: `* to src/buster/one.h" },
    { "a pattern that git reads in its own way", "sed -i '/^file /a to src/buster/one.h new.kind' " BUSTER_MOVES_FORCED, "says something else: `new.kind to src/buster/one.h" },
    { "a list in force that can't be read", "rm " BUSTER_MOVES_FORCED " && ln -s nowhere " BUSTER_MOVES_FORCED, "restructure.names can't be read in the candidate" },
    { "a new list whose name a shell reads", "printf 'staged\\n' > '" BUSTER_MOVES_DIRECTORY "restructure.$(touch ran).names'", "a list of names has a name that can't be read" },
    { "one with a quote in its name", "printf 'staged\\n' > \"" BUSTER_MOVES_DIRECTORY "restructure.'; touch ran; '.names\"", "a list of names has a name that can't be read" },
    { "one that git quotes", "printf 'staged\\n' > \"$(printf '" BUSTER_MOVES_DIRECTORY "restructure.\\303\\251.names')\"", "a list of names has a name that can't be read" },
    { "a list with a zero byte", "printf '\\000' >> " BUSTER_MOVES_STAGED, "restructure.next.names can't be read in the candidate" },
};

#define BUSTER_MOVES_CASES (sizeof(moves_cases) / sizeof(moves_cases[0]))

// Where `staged` counts. The self-test of restructure.c reads each of these, too, and both have to say the same. A list that it refuses isn't out of force here.
typedef struct MovesStaged MovesStaged;
struct MovesStaged
{
    const char* list;
    bool staged;
};

static const MovesStaged moves_staged_cases[] = {
    { "staged\nfile a.c\nto b.c x\n", true },
    { "file a.c\nto b.c x\n", false },
    { "# A comment\n\n  staged\t \nfile a.c\n", true },
    { "staged\r\nfile a.c\n", false },
    { "units ld\nstaged\nfile a.c\n", true },
    { "staged\nunits ld cc\nfile a.c\n", true },
    { "new b.h\n| #pragma once\nstaged\nfile a.c\n", true },
    { "new b.h\n| staged\nfile a.c\n", false },
    { "file a.c\nstaged\n", false },
    { "units ld\nfile a.c\nstaged\n", false },
    { "staged now\nfile a.c\n", false },
    { "staged # not yet\nfile a.c\n", false },
    { "# staged\nfile a.c\n", false },
    { "Staged\nfile a.c\n", false },
    { "staged\n", true },
};
#define BUSTER_MOVES_STAGED_CASES (sizeof(moves_staged_cases) / sizeof(moves_staged_cases[0]))

static bool moves_test_staged(void)
{
    bool good = true;
    for (uint32_t i = 0u; i < BUSTER_MOVES_STAGED_CASES; i += 1u)
    {
        bool staged = false;
        (void)moves_said(moves_staged_cases[i].list, &staged);
        if (staged != moves_staged_cases[i].staged)
        {
            printf("::error::moves: a list is %s: %s\n", staged ? "out of force" : "in force", moves_staged_cases[i].list);
            good = false;
        }
    }
    return good;
}

// A small repository with a list in force and one that isn't, or NULL. Its commit has the tag `start`, and also `base` until a case moves main.
static const char* moves_test_repository(void)
{
    char* const root = moves_git("/", 0, "--version") != NULL ? moves_text("/tmp/moves-test-XXXXXX") : NULL;
    const char* const lists = "file src/buster/a.c\\n# A comment\\nto src/buster/one.c one_first one_*\\nin src/buster/one.h one_last\\ninclude src/buster/one.c\\nnew src/buster/one.h\\n| #pragma once\\n";
    const bool made = root != NULL && mkdtemp(root) != NULL &&
                      system(moves_text("cd '%s' && git init -q -b main . && git config user.name test && git config user.email test@example.com && git config commit.gpgsign false && git config core.hooksPath /dev/null && "
                                        "mkdir -p " BUSTER_MOVES_DIRECTORY " && echo 'int one_first, one_last, other_name;' > src/buster/a.c && echo '// moves' > " BUSTER_MOVES_DIRECTORY "restructure.c && echo 'file x y' > " BUSTER_MOVES_MAP
                                        " && printf '%s' > " BUSTER_MOVES_FORCED " && printf 'staged\\n%s' > " BUSTER_MOVES_STAGED " && git add -A && git commit -q -m base && git tag start && git tag base",
                                        root, lists, lists)) == 0;
    return made ? root : NULL;
}

// Makes a case's candidate, and returns the paths that it changes, or NULL. `base` is main as it is then, and the candidate what merging the branch gives.
static const char* moves_test_files(const char* root, const MovesCase* test)
{
    const bool made = system(moves_text("cd '%s' && later() { after=$1; }; after=true; git checkout -q -f start && git clean -fdq && git reset -q --hard && { %s; } && git add -A && git commit -q --allow-empty -m own && "
                                        "git tag -f own > /dev/null && git checkout -q -f start && eval \"$after\" && git add -A && git commit -q --allow-empty -m main && git tag -f base > /dev/null && "
                                        "git merge -q --no-ff --no-commit own > /dev/null",
                                        root, test->command)) == 0;
    return made ? moves_git(root, 0, "diff --cached --no-renames --name-only base") : NULL;
}

// What `moves_need` says of a case's working tree, and in ONE whether it says the same of a commit with that, when the tree is the base's again.
static const char* moves_test_need(const char* root, const char* files, bool* one)
{
    const char* const need = moves_need(root, "base", NULL, files);
    const bool made = system(moves_text("cd '%s' && git commit -q --allow-empty -m candidate && git tag -f candidate > /dev/null && git checkout -q -f base", root)) == 0;
    const char* const again = moves_need(root, "base", "candidate", files);
    // No file's name has run as a command (`ran`).
    *one = made && access("ran", F_OK) != 0 && (need == NULL) == (again == NULL) && (need == NULL || strcmp(need, again) == 0);
    return need;
}

static bool moves_test_answer(const MovesCase* test, const char* need)
{
    const bool good = test->need == NULL ? need == NULL : need != NULL && strstr(need, test->need) != NULL;
    if (!good)
    {
        printf("::error::moves: %s: it says `%s` instead of `%s`\n", test->what, need != NULL ? need : "no receipt", test->need != NULL ? test->need : "no receipt");
    }
    return good;
}
