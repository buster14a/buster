// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2027 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Fixture test for the shared search command-line helpers of #5715 and the multi-word command survival of #7187.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <dirent.h>
#include <stdarg.h>
#include <sys/stat.h>
#include "../../compiler/search.h"

enum
{
    MAX_PROFILES = 64,
    MAX_PROFILE_BYTES = 128,
    MAX_PATH = 1024,
};

static WfSearch new_search(void)
{
    WfSearch search;
    memset(&search, 0, sizeof(search));
    return search;
}

static bool expect(bool condition, const char* name)
{
    if (!condition)
    {
        fprintf(stderr, "search-modes: FAIL %s\n", name);
    }
    return condition;
}

static bool join_path(char* out, size_t size, const char* directory, const char* name)
{
    const int written = snprintf(out, size, "%s/%s", directory, name);
    return written > 0 && (size_t)written < size;
}

static bool write_text(const char* path, const char* text)
{
    FILE* const file = fopen(path, "wb");
    bool ok = file != NULL;
    if (file != NULL)
    {
        const bool wrote = fputs(text, file) >= 0;
        const bool closed = fclose(file) == 0;
        ok = wrote && closed;
    }
    return ok;
}

static bool write_formatted(const char* path, const char* format, ...)
{
    char content[BUSTER_SEARCH_LINE];
    va_list args;
    va_start(args, format);
    const int written = vsnprintf(content, sizeof(content), format, args);
    va_end(args);
    bool ok = written > 0 && (size_t)written < sizeof(content);
    if (ok)
    {
        ok = write_text(path, content);
    }
    return ok;
}

static bool write_executable(const char* path)
{
    const bool wrote = write_text(path, "#!/bin/sh\nexit 0\n");
    return wrote && chmod(path, 0755) == 0;
}

static bool write_args_modes(const char* path, const char* stub_path, uint32_t args)
{
    char content[BUSTER_SEARCH_LINE];
    const int head = snprintf(content, sizeof(content), "p\tO0\t%s", stub_path);
    size_t length = 0;
    bool ok = head > 0 && (size_t)head < sizeof(content);
    if (ok)
    {
        length = (size_t)head;
    }
    for (uint32_t i = 0; ok && i < args; i += 1)
    {
        const int added = snprintf(content + length, sizeof(content) - length, "\t-a");
        ok = added > 0 && length + (size_t)added < sizeof(content);
        if (ok)
        {
            length += (size_t)added;
        }
    }
    if (ok)
    {
        const int added = snprintf(content + length, sizeof(content) - length, "\n");
        ok = added == 1;
    }
    if (ok)
    {
        ok = write_text(path, content);
    }
    return ok;
}

static bool command_matches(const WfCommand* command, const char* const* words, size_t count)
{
    bool ok = command->count == count;
    for (size_t i = 0; ok && i < count; i += 1)
    {
        ok = strcmp(command->words[i], words[i]) == 0;
    }
    return ok;
}

static bool open_accepts(const char* modes_path, const char* profile, uint32_t required)
{
    WfSearch search = new_search();
    bool ok = wf_search_option(&search, "--modes", modes_path) && wf_search_option(&search, "--profile", profile);
    if (ok)
    {
        ok = wf_search_open(&search, required);
        if (ok)
        {
            ok = wf_search_close(&search);
        }
    }
    return ok;
}

static bool file_equals(const char* path, const char* expected)
{
    FILE* const file = fopen(path, "rb");
    bool ok = file != NULL;
    if (file != NULL)
    {
        char buffer[BUSTER_SEARCH_LINE];
        const size_t got = fread(buffer, 1, sizeof(buffer), file);
        const size_t wanted = strlen(expected);
        ok = !ferror(file) && got == wanted && memcmp(buffer, expected, got) == 0;
        ok = fclose(file) == 0 && ok;
    }
    return ok;
}

static bool resolve_real_modes(char* out, size_t size)
{
    const char* const direct = "src/samples/compiler/search/modes.tsv";
    const int direct_written = snprintf(out, size, "%s", direct);
    bool ok = direct_written > 0 && (size_t)direct_written < size && access(out, R_OK) == 0;
    if (!ok)
    {
        char source[MAX_PATH];
        const int copied = snprintf(source, sizeof(source), "%s", __FILE__);
        char* const slash = copied > 0 && (size_t)copied < sizeof(source) ? strrchr(source, '/') : NULL;
        if (slash != NULL)
        {
            *slash = '\0';
            const int written = snprintf(out, size, "%s/../../../../src/samples/compiler/search/modes.tsv", source);
            ok = written > 0 && (size_t)written < size && access(out, R_OK) == 0;
        }
    }
    return ok;
}

static bool validate_real_modes(const char* modes_path, const char* rewritten_path, const char* stub_path, char profiles[][MAX_PROFILE_BYTES], uint32_t* masks, size_t* count)
{
    FILE* const source = fopen(modes_path, "r");
    FILE* const target = source != NULL ? fopen(rewritten_path, "w") : NULL;
    bool ok = source != NULL && target != NULL;
    char line[BUSTER_SEARCH_LINE];
    while (ok && fgets(line, sizeof(line), source) != NULL)
    {
        const size_t length = strlen(line);
        ok = length > 0 && line[length - 1] == '\n' && strchr(line, '\r') == NULL;
        if (ok && (line[0] == '#' || line[0] == '\n'))
        {
            ok = fputs(line, target) >= 0;
        }
        else if (ok)
        {
            line[length - 1] = '\0';
            char copy[BUSTER_SEARCH_LINE];
            memcpy(copy, line, length);
            char* rest = copy;
            char* const profile = strsep(&rest, "\t");
            char* const level = strsep(&rest, "\t");
            char* const command = strsep(&rest, "\t");
            ok = profile != NULL && profile[0] != '\0' && level != NULL && level[0] == 'O' && level[1] >= '0' && level[1] <= '3' && level[2] == '\0' && command != NULL && command[0] != '\0' && rest != NULL && rest[0] != '\0';
            if (ok)
            {
                char args[BUSTER_SEARCH_LINE];
                memcpy(args, rest, strlen(rest) + 1);
                const char* expected_tier = NULL;
                if (strncmp(profile, "v3/", 3) == 0)
                {
                    expected_tier = "--host-tier=v3";
                }
                else if (strncmp(profile, "vector/", 7) == 0)
                {
                    expected_tier = "--host-tier=zen5";
                }
                uint32_t tier_count = 0;
                char* cursor = args;
                while (ok && cursor != NULL)
                {
                    char* const word = strsep(&cursor, "\t");
                    ok = word[0] != '\0';
                    if (ok && strncmp(word, "--host-tier=", 12) == 0)
                    {
                        tier_count += 1;
                        ok = expected_tier != NULL && strcmp(word, expected_tier) == 0;
                    }
                }
                ok = ok && tier_count == 1;
                size_t index = *count;
                if (ok)
                {
                    for (size_t i = 0; i < *count && index == *count; i += 1)
                    {
                        if (strcmp(profiles[i], profile) == 0)
                        {
                            index = i;
                        }
                    }
                    if (index == *count)
                    {
                        const size_t name_length = strlen(profile);
                        ok = *count < (size_t)MAX_PROFILES && name_length < (size_t)MAX_PROFILE_BYTES;
                        if (ok)
                        {
                            memcpy(profiles[index], profile, name_length + 1);
                            masks[index] = 0;
                            *count += 1;
                        }
                    }
                    if (ok)
                    {
                        masks[index] |= (uint32_t)1 << (level[1] - '0');
                    }
                }
                if (ok)
                {
                    const int written = fprintf(target, "%s\t%s\t%s\t%s\n", profile, level, stub_path, rest);
                    ok = written > 0;
                }
            }
        }
    }
    ok = ok && !ferror(source) && !ferror(target);
    if (source != NULL)
    {
        ok = fclose(source) == 0 && ok;
    }
    if (target != NULL)
    {
        ok = fclose(target) == 0 && ok;
    }
    for (size_t i = 0; ok && i < *count; i += 1)
    {
        ok = masks[i] == 0xF;
    }
    ok = ok && *count > 0;
    return ok;
}

static bool test_seed(void)
{
    bool ok = true;
    WfSearch search = new_search();
    ok = expect(wf_search_seed(&search, "1") && search.seed == 1, "seed accepts 1") && ok;
    search = new_search();
    ok = expect(wf_search_seed(&search, "42") && search.seed == 42, "seed accepts 42") && ok;
    search = new_search();
    ok = expect(wf_search_seed(&search, "16777215") && search.seed == (uint32_t)((1 << 24) - 1), "seed accepts 2^24-1") && ok;
    const char* const bad[] = {
        "0",
        "16777216",
        "-1",
        "abc",
        "",
        "42x",
    };
    const char* const bad_names[] = {
        "seed rejects zero",
        "seed rejects 2^24",
        "seed rejects negative",
        "seed rejects non-digit",
        "seed rejects empty",
        "seed rejects trailing junk",
    };
    for (size_t i = 0; i < BUSTER_ARRAY_LENGTH(bad); i += 1)
    {
        search = new_search();
        ok = expect(!wf_search_seed(&search, bad[i]) && search.seed == 0, bad_names[i]) && ok;
    }
    search = new_search();
    const bool first = wf_search_seed(&search, "1");
    const bool duplicate = wf_search_seed(&search, "42");
    ok = expect(first && !duplicate && search.seed == 1, "seed rejects duplicate call") && ok;
    return ok;
}

static bool test_options(void)
{
    bool ok = true;
    WfSearch search = new_search();
    const bool modes = wf_search_option(&search, "--modes", "m");
    const bool profile = wf_search_option(&search, "--profile", "p");
    const bool events = wf_search_option(&search, "--events", "e");
    ok = expect(modes && profile && events && strcmp(search.modes, "m") == 0 && strcmp(search.profile, "p") == 0 && strcmp(search.events, "e") == 0, "option accepts known names") && ok;
    search = new_search();
    ok = expect(!wf_search_option(&search, "--unknown", "v") && search.modes == NULL && search.profile == NULL && search.events == NULL, "option rejects unknown name") && ok;
    const char* const names[] = {
        "--modes",
        "--profile",
        "--events",
    };
    for (size_t i = 0; i < BUSTER_ARRAY_LENGTH(names); i += 1)
    {
        search = new_search();
        ok = expect(!wf_search_option(&search, names[i], "") && search.modes == NULL && search.profile == NULL && search.events == NULL, "option rejects empty value") && ok;
    }
    search = new_search();
    const bool modes_a = wf_search_option(&search, "--modes", "first");
    const bool modes_b = wf_search_option(&search, "--modes", "second");
    ok = expect(modes_a && !modes_b && strcmp(search.modes, "first") == 0, "option rejects duplicate --modes") && ok;
    search = new_search();
    const bool profile_a = wf_search_option(&search, "--profile", "first");
    const bool profile_b = wf_search_option(&search, "--profile", "second");
    ok = expect(profile_a && !profile_b && strcmp(search.profile, "first") == 0, "option rejects duplicate --profile") && ok;
    search = new_search();
    const bool events_a = wf_search_option(&search, "--events", "first");
    const bool events_b = wf_search_option(&search, "--events", "second");
    ok = expect(events_a && !events_b && strcmp(search.events, "first") == 0, "option rejects duplicate --events") && ok;
    return ok;
}

static bool test_open(const char* directory, const char* stub_path, const char* nonexec_path)
{
    bool ok = true;
    char modes_path[MAX_PATH];
    char bad_path[MAX_PATH];
    char events_path[MAX_PATH];
    char missing_path[MAX_PATH];
    ok = join_path(modes_path, sizeof(modes_path), directory, "modes.tsv") && ok;
    ok = join_path(bad_path, sizeof(bad_path), directory, "bad.tsv") && ok;
    ok = join_path(events_path, sizeof(events_path), directory, "events-existing.tsv") && ok;
    ok = join_path(missing_path, sizeof(missing_path), directory, "missing.tsv") && ok;
    if (ok)
    {
        const bool valid_written = write_formatted(modes_path, "test/plain\tO0\t%s\tcc\t--host-tier=v3\t-O0\ntest/plain\tO2\t%s\tcc\t--host-tier=v3\t-O2\t-march=x86-64-v3\n", stub_path, stub_path);
        ok = expect(valid_written, "write multiword modes table") && ok;
        WfSearch search = new_search();
        const bool valid_options = wf_search_option(&search, "--modes", modes_path) && wf_search_option(&search, "--profile", "test/plain");
        const bool valid_open = valid_options && wf_search_open(&search, 0x5);
        const bool valid_close = valid_open && wf_search_close(&search);
        ok = expect(valid_open && valid_close, "open accepts multiword table") && ok;
        const char* const words0[] = {
            stub_path,
            "cc",
            "--host-tier=v3",
            "-O0",
        };
        const char* const words2[] = {
            stub_path,
            "cc",
            "--host-tier=v3",
            "-O2",
            "-march=x86-64-v3",
        };
        ok = expect(valid_open && command_matches(&search.command[0], words0, BUSTER_ARRAY_LENGTH(words0)), "command 0 keeps subcommand words") && ok;
        ok = expect(valid_open && command_matches(&search.command[2], words2, BUSTER_ARRAY_LENGTH(words2)), "command 2 keeps subcommand words") && ok;
        ok = expect(valid_open && search.command[1].count == 0 && search.command[3].count == 0, "unlisted levels stay empty") && ok;

        search = new_search();
        const bool only_modes_set = wf_search_option(&search, "--modes", modes_path);
        const bool only_modes_open = only_modes_set && wf_search_open(&search, 0);
        ok = expect(only_modes_set && !only_modes_open, "open rejects --modes without --profile") && ok;
        search = new_search();
        const bool only_profile_set = wf_search_option(&search, "--profile", "test/plain");
        const bool only_profile_open = only_profile_set && wf_search_open(&search, 0);
        ok = expect(only_profile_set && !only_profile_open, "open rejects --profile without --modes") && ok;

        ok = expect(!open_accepts(missing_path, "p", 1), "open rejects missing modes file") && ok;

        const bool crlf_written = write_formatted(bad_path, "p\tO0\t%s\r\n", stub_path);
        ok = expect(crlf_written && !open_accepts(bad_path, "p", 1), "open rejects CR line endings") && ok;
        const bool nonl_written = write_formatted(bad_path, "p\tO0\t%s", stub_path);
        ok = expect(nonl_written && !open_accepts(bad_path, "p", 1), "open rejects missing trailing newline") && ok;

        const char* const bad_level_formats[] = {
            "p\tO4\t%s\n",
            "p\tO\t%s\n",
            "p\tO0x\t%s\n",
        };
        const char* const bad_level_names[] = {
            "open rejects O4",
            "open rejects bare O",
            "open rejects O0x",
        };
        for (size_t i = 0; i < BUSTER_ARRAY_LENGTH(bad_level_formats); i += 1)
        {
            const bool written = write_formatted(bad_path, bad_level_formats[i], stub_path);
            ok = expect(written && !open_accepts(bad_path, "p", 1), bad_level_names[i]) && ok;
        }

        const bool duplicate_written = write_formatted(bad_path, "p\tO0\t%s\np\tO0\t%s\n", stub_path, stub_path);
        ok = expect(duplicate_written && !open_accepts(bad_path, "p", 1), "open rejects duplicate level") && ok;
        const bool partial_written = write_formatted(bad_path, "p\tO0\t%s\n", stub_path);
        ok = expect(partial_written && !open_accepts(bad_path, "p", 3), "open rejects missing required level") && ok;
        const bool empty_written = write_formatted(bad_path, "p\tO0\t%s\t\targ\n", stub_path);
        ok = expect(empty_written && !open_accepts(bad_path, "p", 1), "open rejects empty word") && ok;

        const bool many_ok_written = write_args_modes(bad_path, stub_path, BUSTER_SEARCH_ARGS - 1);
        ok = expect(many_ok_written && open_accepts(bad_path, "p", 1), "open accepts 16 words") && ok;
        const bool many_bad_written = write_args_modes(bad_path, stub_path, BUSTER_SEARCH_ARGS);
        ok = expect(many_bad_written && !open_accepts(bad_path, "p", 1), "open rejects 17 words") && ok;

        const bool nonexec_written = write_formatted(bad_path, "p\tO0\t%s\n", nonexec_path);
        ok = expect(nonexec_written && !open_accepts(bad_path, "p", 1), "open rejects non-executable command") && ok;

        const bool existing_written = write_text(events_path, "keep\n");
        search = new_search();
        const bool events_set = existing_written && wf_search_option(&search, "--modes", modes_path) && wf_search_option(&search, "--profile", "test/plain") && wf_search_option(&search, "--events", events_path);
        const bool events_open = events_set && wf_search_open(&search, 0x5);
        ok = expect(events_set && !events_open && search.output == NULL && file_equals(events_path, "keep\n"), "open rejects existing events file") && ok;
    }
    return ok;
}

static bool test_real_modes(const char* directory, const char* stub_path)
{
    bool ok = true;
    char real_path[MAX_PATH];
    char rewritten_path[MAX_PATH];
    char profiles[MAX_PROFILES][MAX_PROFILE_BYTES];
    uint32_t masks[MAX_PROFILES];
    size_t count = 0;
    ok = expect(resolve_real_modes(real_path, sizeof(real_path)), "real modes.tsv found") && ok;
    ok = join_path(rewritten_path, sizeof(rewritten_path), directory, "real-rewritten.tsv") && ok;
    if (ok)
    {
        ok = expect(validate_real_modes(real_path, rewritten_path, stub_path, profiles, masks, &count), "real modes.tsv table is valid") && ok;
    }
    if (ok)
    {
        for (size_t i = 0; ok && i < count; i += 1)
        {
            WfSearch search = new_search();
            const bool options = wf_search_option(&search, "--modes", rewritten_path) && wf_search_option(&search, "--profile", profiles[i]);
            const bool opened = options && wf_search_open(&search, 0xF);
            const bool closed = opened && wf_search_close(&search);
            ok = expect(options && opened && closed, "real modes.tsv opens every profile") && ok;
        }
    }
    return ok;
}

static bool test_events(const char* directory)
{
    bool ok = true;
    char events_path[MAX_PATH];
    ok = join_path(events_path, sizeof(events_path), directory, "events-out.tsv") && ok;
    if (ok)
    {
        WfSearch search = new_search();
        const bool set = wf_search_option(&search, "--events", events_path);
        const bool opened = set && wf_search_open(&search, 0);
        if (opened)
        {
            wf_search_event(&search, "tok", "kind", "cause", "a\\b\nc\td\re", "p\\q\nr\ts\rv");
            wf_search_event(&search, "tok2", "k2", "c2", "m2", "p2");
            wf_search_total(&search, 12, 34);
        }
        const bool closed = opened && wf_search_close(&search);
        const char* const expected =
            "tok\tkind\tcause\ta\\\\b\\nc\\td\\re\tp\\\\q\\nr\\ts\\rv\n"
            "tok2\tk2\tc2\tm2\tp2\n"
            "total\t12\t34\n";
        ok = expect(set && opened && closed, "events file opens and closes") && ok;
        ok = expect(closed && file_equals(events_path, expected), "events escaping and total") && ok;
    }
    return ok;
}

static void remove_tree(const char* directory)
{
    DIR* const dir = opendir(directory);
    if (dir != NULL)
    {
        struct dirent* entry = readdir(dir);
        while (entry != NULL)
        {
            if (strcmp(entry->d_name, ".") != 0 && strcmp(entry->d_name, "..") != 0)
            {
                char path[MAX_PATH];
                if (join_path(path, sizeof(path), directory, entry->d_name))
                {
                    unlink(path);
                }
            }
            entry = readdir(dir);
        }
        closedir(dir);
    }
    rmdir(directory);
}

int main(void)
{
    bool ok = true;
    char directory[MAX_PATH];
    const char* tmp = getenv("TMPDIR");
    if (tmp == NULL || *tmp == '\0')
    {
        tmp = "/tmp";
    }
    const int made = snprintf(directory, sizeof(directory), "%s/search-modes.XXXXXX", tmp);
    ok = expect(made > 0 && (size_t)made < sizeof(directory) && mkdtemp(directory) != NULL, "temporary directory created") && ok;
    if (ok)
    {
        char stub_path[MAX_PATH];
        char nonexec_path[MAX_PATH];
        ok = join_path(stub_path, sizeof(stub_path), directory, "stub") && ok;
        ok = join_path(nonexec_path, sizeof(nonexec_path), directory, "noexec") && ok;
        if (ok)
        {
            const bool stub_written = write_executable(stub_path);
            const bool nonexec_written = write_text(nonexec_path, "not executable\n") && chmod(nonexec_path, 0644) == 0;
            ok = expect(stub_written && nonexec_written, "test executables written") && ok;
        }
        if (ok)
        {
            ok = expect(test_seed(), "seed") && ok;
            ok = expect(test_options(), "options") && ok;
            ok = expect(test_open(directory, stub_path, nonexec_path), "open") && ok;
            ok = expect(test_real_modes(directory, stub_path), "real modes") && ok;
            ok = expect(test_events(directory), "events") && ok;
        }
        remove_tree(directory);
    }
    return ok ? 0 : 1;
}
