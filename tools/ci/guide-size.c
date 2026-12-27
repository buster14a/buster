// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The size limits of the instructions every agent session loads (AGENTS.md, "Reading and maintaining this guide"), and of
// the wavefront compiler's guides:
//
//   guide-size --self-test | check
//
// `check`, from the repository root, fails unless AGENTS.md holds 1 to 24,000 bytes (Google Antigravity's per-file rule
// cap, so nothing truncates silently) and CLAUDE.md 1 to 1,024, both regular files and not links, and CLAUDE.md has the
// line that imports AGENTS.md. Each docs/commands/wavefront*.md holds 1 to 60,000 bytes, which a session reads in one
// call: as one file they had grown from 55 KB to 353 KB in six days. CI tooling, with no vector path.

#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define BUSTER_GUIDE_BYTES 24000
#define BUSTER_GUIDE_WRAPPER_BYTES 1024
#define BUSTER_GUIDE_WAVEFRONT_BYTES 60000

static bool within(const char* path, long budget, const char* advice, bool quiet)
{
    struct stat status;
    const bool regular = lstat(path, &status) == 0 && S_ISREG(status.st_mode);
    const bool fits = regular && status.st_size >= 1 && status.st_size <= budget;
    if (!quiet && !regular)
    {
        fprintf(stderr, "%s must be a regular, non-symlink file.\n", path);
    }
    else if (!quiet && !fits)
    {
        fprintf(stderr, "%s: %lld bytes; allowed range is 1..%ld bytes. %s\n", path, (long long)status.st_size, budget, advice);
    }
    else if (!quiet)
    {
        printf("%s: %lld / %ld bytes\n", path, (long long)status.st_size, budget);
    }
    return fits;
}

// Whether `directory` has wavefront.md, the guides' index, and every wavefront*.md there is within its budget. A directory
// that can't be read to its end fails.
static bool wavefront_guides(const char* directory, bool quiet)
{
    static const char start[] = "wavefront";
    static const char end[] = ".md";
    DIR* stream = opendir(directory);
    bool index = false;
    bool fit = stream != NULL;
    errno = 0;
    for (struct dirent* entry = stream != NULL ? readdir(stream) : NULL; entry != NULL; entry = readdir(stream))
    {
        const char* name = entry->d_name;
        const size_t length = strlen(name);
        if (length >= sizeof(start) - 1 + sizeof(end) - 1 && strncmp(name, start, sizeof(start) - 1) == 0 && strcmp(name + length - (sizeof(end) - 1), end) == 0)
        {
            char path[PATH_MAX];
            snprintf(path, sizeof(path), "%s/%s", directory, name);
            const bool fits = within(path, BUSTER_GUIDE_WAVEFRONT_BYTES, "Split it by subject, or move what a fixture or a function does into its own comment.", quiet);
            fit = fit && fits;
            index = index || strcmp(name, "wavefront.md") == 0;
        }
        // What readdir sets at an error, and leaves alone at the end.
        errno = 0;
    }
    fit = fit && errno == 0;
    if (stream != NULL)
    {
        closedir(stream);
    }
    if (!quiet && !index)
    {
        fprintf(stderr, "%s/wavefront.md, the wavefront guides' index, is missing.\n", directory);
    }
    return fit && index;
}

static bool imports_guide(const char* path)
{
    FILE* file = fopen(path, "r");
    char line[256];
    bool found = false;
    while (file != NULL && !found && fgets(line, sizeof(line), file) != NULL)
    {
        found = strcmp(line, "@AGENTS.md\n") == 0 || strcmp(line, "@AGENTS.md") == 0;
    }
    if (file != NULL)
    {
        fclose(file);
    }
    return found;
}

static bool write_repeated(const char* path, const char* text, size_t count)
{
    FILE* file = fopen(path, "wb");
    bool written = file != NULL;
    for (size_t i = 0; written && i < count; i += 1)
    {
        written = fputs(text, file) >= 0;
    }
    return file != NULL && fclose(file) == 0 && written;
}

static int self_test(void)
{
    // A file of `count` copies of `text`, which passes within `budget` or not.
    static const struct
    {
        const char* text;
        size_t count;
        long budget;
        bool fits;
    } sizes[] = {
        { "x", 0, BUSTER_GUIDE_BYTES, false },
        { "x", 1, BUSTER_GUIDE_BYTES, true },
        { "x", 23999, BUSTER_GUIDE_BYTES, true },
        { "x", 24000, BUSTER_GUIDE_BYTES, true },
        { "x", 24001, BUSTER_GUIDE_BYTES, false },
        { "x", 1024, BUSTER_GUIDE_WRAPPER_BYTES, true },
        { "x", 1025, BUSTER_GUIDE_WRAPPER_BYTES, false },
        // Bytes, not characters: 12,000 of two bytes each, and one more.
        { "\303\251", 12000, BUSTER_GUIDE_BYTES, true },
        { "\303\251", 12001, BUSTER_GUIDE_BYTES, false },
    };
    char work[] = "/tmp/guide-size.XXXXXX";
    bool ok = mkdtemp(work) != NULL;
    char guide[PATH_MAX];
    char link[PATH_MAX];
    snprintf(guide, sizeof(guide), "%s/guide", work);
    snprintf(link, sizeof(link), "%s/link", work);
    for (size_t i = 0; ok && i < sizeof(sizes) / sizeof(sizes[0]); i += 1)
    {
        ok = write_repeated(guide, sizes[i].text, sizes[i].count) && within(guide, sizes[i].budget, "", true) == sizes[i].fits;
        if (!ok)
        {
            printf("::error::guide-size's self-test failed on %zu times \"%s\" within %ld bytes.\n", sizes[i].count, sizes[i].text, sizes[i].budget);
        }
    }
    static const struct
    {
        const char* text;
        bool imports;
    } wrappers[] = {
        { "@AGENTS.md\n\nRead it.\n", true },
        { "Read this.\n@AGENTS.md", true },
        { "See @AGENTS.md\n", false },
        { "@AGENTS.md too\n", false },
    };
    for (size_t i = 0; ok && i < sizeof(wrappers) / sizeof(wrappers[0]); i += 1)
    {
        ok = write_repeated(guide, wrappers[i].text, 1) && imports_guide(guide) == wrappers[i].imports;
        if (!ok)
        {
            printf("::error::guide-size's self-test failed on the wrapper \"%s\".\n", wrappers[i].text);
        }
    }
    // A link to a file that passes, a directory and nothing.
    if (ok)
    {
        ok = within(guide, BUSTER_GUIDE_BYTES, "", true) && symlink("guide", link) == 0 && !within(link, BUSTER_GUIDE_BYTES, "", true) &&
             !within(work, BUSTER_GUIDE_BYTES, "", true) && unlink(link) == 0 && !within(link, BUSTER_GUIDE_BYTES, "", true);
        if (!ok)
        {
            printf("::error::guide-size's self-test failed on what is no regular file.\n");
        }
    }
    // The wavefront guides, a file more at each step: no directory, no guide, a guide without the index, the index and it,
    // a full guide, a file that is no guide, and a guide over its budget.
    ok = ok && !wavefront_guides(link, true);
    static const struct
    {
        const char* name;
        size_t bytes;
        bool pass;
    } guides[] = {
        { "commands.md", BUSTER_GUIDE_WAVEFRONT_BYTES + 1, false },
        { "wavefront-timing.md", 1, false },
        { "wavefront.md", 1, true },
        { "wavefront-full.md", BUSTER_GUIDE_WAVEFRONT_BYTES, true },
        { "wavefront-notes.txt", BUSTER_GUIDE_WAVEFRONT_BYTES + 1, true },
        { "wavefront-over.md", BUSTER_GUIDE_WAVEFRONT_BYTES + 1, false },
    };
    char paths[sizeof(guides) / sizeof(guides[0])][PATH_MAX];
    for (size_t i = 0; i < sizeof(guides) / sizeof(guides[0]); i += 1)
    {
        snprintf(paths[i], sizeof(paths[i]), "%s/%s", work, guides[i].name);
        if (ok)
        {
            ok = write_repeated(paths[i], "x", guides[i].bytes) && wavefront_guides(work, true) == guides[i].pass;
            if (!ok)
            {
                printf("::error::guide-size's self-test failed on the wavefront guides with %s.\n", guides[i].name);
            }
        }
    }
    for (size_t i = 0; i < sizeof(guides) / sizeof(guides[0]); i += 1)
    {
        unlink(paths[i]);
    }
    unlink(link);
    unlink(guide);
    rmdir(work);
    if (ok)
    {
        printf("guide-size --self-test: passed\n");
    }
    return ok ? 0 : 1;
}

int main(int argc, char** argv)
{
    int result = 2;
    if (argc == 2 && strcmp(argv[1], "--self-test") == 0)
    {
        result = self_test();
    }
    else if (argc == 2 && strcmp(argv[1], "check") == 0)
    {
        const bool guide = within("AGENTS.md", BUSTER_GUIDE_BYTES, "Move detail to docs/commands/.", false);
        const bool wrapper = within("CLAUDE.md", BUSTER_GUIDE_WRAPPER_BYTES, "Move detail to docs/commands/.", false);
        const bool imports = imports_guide("CLAUDE.md");
        const bool guides = wavefront_guides("docs/commands", false);
        if (!guide || !wrapper)
        {
            printf("::error::Keep shared rules and a compact index in AGENTS.md; move module and command detail to docs/commands/. Keep CLAUDE.md a small import wrapper.\n");
        }
        if (!imports)
        {
            printf("::error::CLAUDE.md must import the shared AGENTS.md instructions.\n");
        }
        if (!guides)
        {
            printf("::error::Each docs/commands/wavefront*.md holds at most %d bytes, and docs/commands/wavefront.md lists them. Split a full guide by subject.\n",
                   BUSTER_GUIDE_WAVEFRONT_BYTES);
        }
        result = guide && wrapper && imports && guides ? 0 : 1;
    }
    else
    {
        fputs("usage: guide-size --self-test | check\n", stderr);
    }
    return result;
}
