// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Request policy and API-boundary fixtures. These tests use no network,
// candidate compiler build, benchmark run, or self-hosted runner.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <ftw.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

static char root[4096];
static char work[4096];
static unsigned checks;

static int remove_entry(const char* path, const struct stat* info, int kind, struct FTW* walk)
{
    (void)info;
    (void)kind;
    (void)walk;
    return remove(path) == 0 || errno == ENOENT ? 0 : -1;
}

static void cleanup_fixture(void)
{
    const char* keep = getenv("BENCH_FIXTURE_KEEP");
    if (keep != NULL && strcmp(keep, "1") == 0)
    {
        fprintf(stderr, "Retained offline fixtures: %s\n", work);
    }
    else if (work[0] != 0)
    {
        (void)nftw(work, remove_entry, 32, FTW_DEPTH | FTW_PHYS);
    }
}

static void fail_fixture(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    fputs("bench-request fixtures: ", stderr);
    vfprintf(stderr, format, arguments);
    fputc('\n', stderr);
    va_end(arguments);
    exit(1);
}

static void format_text(char* out, size_t capacity, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    int length = vsnprintf(out, capacity, format, arguments);
    va_end(arguments);
    if (length < 0 || (size_t)length >= capacity)
    {
        fail_fixture("formatted path or command too long");
    }
}

static void checked(void)
{
    checks += 1;
}

static int status_value(int raw)
{
    return raw < 0 ? 1 : WIFEXITED(raw) ? WEXITSTATUS(raw) : WIFSIGNALED(raw) ? 128 + WTERMSIG(raw) : 1;
}

static pid_t start_sh(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    char* command = NULL;
    int size = vasprintf(&command, format, arguments);
    va_end(arguments);
    pid_t child = fork();
    if (child == 0)
    {
        if (size >= 0 && command != NULL)
        {
            execlp("sh", "sh", "-c", command, (char*)NULL);
        }
        _exit(127);
    }
    free(command);
    return child;
}

static int wait_status(pid_t child)
{
    int raw = 0;
    int result = 1;
    bool done = false;
    while (!done)
    {
        pid_t waited = child > 0 ? waitpid(child, &raw, 0) : -1;
        if (waited == child)
        {
            result = status_value(raw);
            done = true;
        }
        else if (waited < 0 && errno == EINTR)
        {
            continue;
        }
        else
        {
            done = true;
        }
    }
    return result;
}

static int sh(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    char* command = NULL;
    int size = vasprintf(&command, format, arguments);
    va_end(arguments);
    int status = 1;
    if (size >= 0 && command != NULL)
    {
        status = status_value(system(command));
    }
    free(command);
    return status;
}

static char* cap_status(int* status, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    char* command = NULL;
    int size = vasprintf(&command, format, arguments);
    va_end(arguments);
    char* result = NULL;
    int code = 1;
    if (size >= 0 && command != NULL)
    {
        FILE* pipe = popen(command, "r");
        if (pipe != NULL)
        {
            size_t capacity = 4096;
            size_t length = 0;
            char* data = malloc(capacity);
            bool ok = data != NULL;
            char chunk[4096];
            while (ok)
            {
                size_t got = fread(chunk, 1, sizeof(chunk), pipe);
                if (got == 0)
                {
                    break;
                }
                if (length + got + 1 > capacity)
                {
                    while (capacity < length + got + 1)
                    {
                        capacity *= 2;
                    }
                    char* grown = realloc(data, capacity);
                    ok = grown != NULL;
                    data = grown != NULL ? grown : data;
                }
                if (ok)
                {
                    memcpy(data + length, chunk, got);
                    length += got;
                }
            }
            code = status_value(pclose(pipe));
            if (ok)
            {
                while (length > 0 && (data[length - 1] == '\n' || data[length - 1] == '\r'))
                {
                    length -= 1;
                }
                data[length] = 0;
                result = data;
            }
            else
            {
                free(data);
            }
        }
    }
    free(command);
    if (status != NULL)
    {
        *status = code;
    }
    if (result == NULL)
    {
        result = strdup("");
    }
    return result;
}

static char* cap(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    char* command = NULL;
    int size = vasprintf(&command, format, arguments);
    va_end(arguments);
    char* result = NULL;
    if (size >= 0 && command != NULL)
    {
        int status = 0;
        result = cap_status(&status, "%s", command);
    }
    free(command);
    return result != NULL ? result : strdup("");
}

static void must(int status, const char* what)
{
    if (status != 0)
    {
        fail_fixture("%s (status %d)", what, status);
    }
}

static char* read_text(const char* path)
{
    FILE* file = fopen(path, "rb");
    char* data = NULL;
    if (file != NULL)
    {
        if (fseek(file, 0, SEEK_END) == 0)
        {
            long size = ftell(file);
            if (size >= 0)
            {
                rewind(file);
                data = malloc((size_t)size + 1);
                if (data != NULL)
                {
                    size_t got = fread(data, 1, (size_t)size, file);
                    data[got] = 0;
                }
            }
        }
        fclose(file);
    }
    return data;
}

static bool write_text(const char* path, const char* text)
{
    FILE* file = fopen(path, "wb");
    bool ok = file != NULL;
    if (file != NULL)
    {
        size_t length = strlen(text);
        ok = fwrite(text, 1, length, file) == length;
        ok = fclose(file) == 0 && ok;
    }
    return ok;
}

static bool append_text(const char* path, const char* text)
{
    FILE* file = fopen(path, "ab");
    bool ok = file != NULL;
    if (file != NULL)
    {
        size_t length = strlen(text);
        ok = fwrite(text, 1, length, file) == length;
        ok = fclose(file) == 0 && ok;
    }
    return ok;
}

static void write_format(const char* path, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    char* text = NULL;
    int size = vasprintf(&text, format, arguments);
    va_end(arguments);
    if (size < 0 || text == NULL || !write_text(path, text))
    {
        free(text);
        fail_fixture("cannot write %s", path);
    }
    free(text);
}

static void append_format(const char* path, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    char* text = NULL;
    int size = vasprintf(&text, format, arguments);
    va_end(arguments);
    if (size < 0 || text == NULL || !append_text(path, text))
    {
        free(text);
        fail_fixture("cannot append %s", path);
    }
    free(text);
}

static bool copy_file(const char* source, const char* destination)
{
    char* data = read_text(source);
    bool ok = data != NULL && write_text(destination, data);
    free(data);
    return ok;
}

static bool nonempty(const char* path)
{
    struct stat info;
    return stat(path, &info) == 0 && info.st_size > 0;
}

static bool exists(const char* path)
{
    struct stat info;
    return stat(path, &info) == 0;
}

static bool is_dir(const char* path)
{
    struct stat info;
    return stat(path, &info) == 0 && S_ISDIR(info.st_mode);
}

static void show_file(const char* path)
{
    char* data = read_text(path);
    if (data != NULL)
    {
        fputs(data, stderr);
        free(data);
    }
}

static void has(const char* path, const char* line, const char* message)
{
    char* data = read_text(path);
    bool found = false;
    if (data != NULL)
    {
        const char* at = data;
        size_t wanted = strlen(line);
        while (*at != 0 && !found)
        {
            const char* newline = strchr(at, '\n');
            size_t length = newline != NULL ? (size_t)(newline - at) : strlen(at);
            if (length == wanted && memcmp(at, line, length) == 0)
            {
                found = true;
            }
            if (newline == NULL)
            {
                break;
            }
            at = newline + 1;
        }
    }
    if (!found)
    {
        show_file(path);
        free(data);
        fail_fixture("%s", message);
    }
    free(data);
    checked();
}

static bool replace_substring_in_file(const char* path, const char* old_text, const char* new_text)
{
    char* data = read_text(path);
    bool ok = data != NULL;
    char* position = data != NULL ? strstr(data, old_text) : NULL;
    if (ok && position != NULL)
    {
        size_t old_length = strlen(old_text);
        size_t new_length = strlen(new_text);
        size_t prefix = (size_t)(position - data);
        size_t total = strlen(data);
        char* result = malloc(total - old_length + new_length + 1);
        ok = result != NULL;
        if (ok)
        {
            memcpy(result, data, prefix);
            memcpy(result + prefix, new_text, new_length);
            memcpy(result + prefix + new_length, position + old_length, total - prefix - old_length + 1);
            ok = write_text(path, result);
        }
        free(result);
    }
    free(data);
    return ok;
}

static void change_fact(const char* field, const char* value)
{
    char facts[4096];
    format_text(facts, sizeof(facts), "%s/facts.tsv", work);
    char* data = read_text(facts);
    if (data == NULL)
    {
        fail_fixture("missing facts");
    }
    char* output = malloc(strlen(data) + strlen(value) + 64);
    if (output == NULL)
    {
        free(data);
        fail_fixture("out of memory");
    }
    size_t at = 0;
    const char* line = data;
    while (*line != 0)
    {
        const char* newline = strchr(line, '\n');
        size_t length = newline != NULL ? (size_t)(newline - line) + 1 : strlen(line);
        const char* tab = memchr(line, '\t', length);
        if (tab != NULL && (size_t)(tab - line) == strlen(field) && memcmp(line, field, strlen(field)) == 0)
        {
            memcpy(output + at, line, (size_t)(tab + 1 - line));
            at += (size_t)(tab + 1 - line);
            at += (size_t)sprintf(output + at, "%s", value);
            if (newline != NULL)
            {
                output[at++] = '\n';
            }
        }
        else
        {
            memcpy(output + at, line, length);
            at += length;
        }
        if (newline == NULL)
        {
            break;
        }
        line = newline + 1;
    }
    output[at] = 0;
    write_text(facts, output);
    free(output);
    free(data);
}

static long policy_now = 1796040000;
static long policy_requested = 1796040000 - 60;
static long policy_reviewed = 1796040000 - 120;
static const char* policy_head = "dddddddddddddddddddddddddddddddddddddddd";
static const char* policy_head_tree = "eeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeee";
static const char* policy_base = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
static const char* policy_base_tree = "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb";
static const char* policy_controller = "cccccccccccccccccccccccccccccccccccccccc";
static const char* policy_key = "1111111111111111111111111111111111111111111111111111111111111111";
static const char* policy_selection = "2222222222222222222222222222222222222222222222222222222222222222";
static const char* policy_recipe = "4444444444444444444444444444444444444444444444444444444444444444";

static void reset_policy(void)
{
    char pristine[4096];
    char facts[4096];
    char reviews[4096];
    char history[4096];
    format_text(pristine, sizeof(pristine), "%s/pristine.tsv", work);
    format_text(facts, sizeof(facts), "%s/facts.tsv", work);
    format_text(reviews, sizeof(reviews), "%s/reviews.tsv", work);
    format_text(history, sizeof(history), "%s/history.tsv", work);
    if (!copy_file(pristine, facts))
    {
        fail_fixture("cannot reset facts");
    }
    write_format(reviews, "1\t3\tAPPROVED\t%s\twrite\t%ld\tfalse\n", policy_head, policy_reviewed);
    write_text(history, "");
}

static void admission(const char* name, const char* expected)
{
    char command[8192];
    format_text(command, sizeof(command),
        "\"%s/bench\" admit --facts \"%s/facts.tsv\" --reviews \"%s/reviews.tsv\" --history \"%s/history.tsv\" --now %ld --output \"%s/decision.txt\"",
        work, work, work, work, policy_now, work);
    must(sh("%s", command), name);
    char expected_line[128];
    format_text(expected_line, sizeof(expected_line), "admitted=%s", expected);
    char message[256];
    format_text(message, sizeof(message), "%s: unsafe or missing admission", name);
    char path[4096];
    format_text(path, sizeof(path), "%s/decision.txt", work);
    has(path, expected_line, message);
}

static void fact_case(const char* name, const char* field, const char* value)
{
    reset_policy();
    change_fact(field, value);
    admission(name, "false");
}

static void command_case(const char* name, const char* body, const char* decision, const char* mode, const char* selector)
{
    char body_path[4096];
    char output_path[4096];
    format_text(body_path, sizeof(body_path), "%s/body.txt", work);
    format_text(output_path, sizeof(output_path), "%s/command.txt", work);
    write_text(body_path, body);
    must(sh("\"%s/bench\" command --body \"%s\" --output \"%s\"", work, body_path, output_path), name);
    char decision_line[128];
    format_text(decision_line, sizeof(decision_line), "decision=%s", decision);
    char message[256];
    format_text(message, sizeof(message), "%s: unexpected command decision", name);
    has(output_path, decision_line, message);
    if (mode != NULL)
    {
        char mode_line[128];
        format_text(mode_line, sizeof(mode_line), "mode=%s", mode);
        format_text(message, sizeof(message), "%s: wrong mode", name);
        has(output_path, mode_line, message);
    }
    if (selector != NULL)
    {
        char selector_line[128];
        format_text(selector_line, sizeof(selector_line), "selector=%s", selector);
        format_text(message, sizeof(message), "%s: wrong selector", name);
        has(output_path, selector_line, message);
    }
}

static void write_pristine(void)
{
    char pristine[4096];
    format_text(pristine, sizeof(pristine), "%s/pristine.tsv", work);
    write_format(pristine,
        "repository_id\t1421805693\n"
        "pr\t42\n"
        "comment_id\t101\n"
        "requester_id\t1\n"
        "requester_permission\twrite\n"
        "author_id\t2\n"
        "state\topen\n"
        "draft\tfalse\n"
        "head_repository_id\t1421805693\n"
        "base_repository_id\t1421805693\n"
        "base_ref\tmain\n"
        "head\t%s\n"
        "head_tree\t%s\n"
        "base\t%s\n"
        "base_tree\t%s\n"
        "controller\t%s\n"
        "recipe\t%s\n"
        "selection\t%s\n"
        "mode\tselected\n"
        "selector\t-\n"
        "requested_at\t%ld\n"
        "key\t%s\n",
        policy_head, policy_head_tree, policy_base, policy_base_tree, policy_controller,
        policy_recipe, policy_selection, policy_requested, policy_key);
}

static void run_policy(void)
{
    write_pristine();
    struct CommandCase
    {
        const char* name;
        const char* body;
        const char* decision;
        const char* mode;
        const char* selector;
    };
    const struct CommandCase command_cases[] = {
        { "default", "/bench", "command", "selected", "-" },
        { "named", "/bench import", "command", "named", "import" },
        { "wavefront", "/bench wavefront", "command", "named", "wavefront" },
        { "compare", "/bench compare", "command", "compare", "-" },
        { "full", "/bench full", "command", "full", "-" },
        { "terminal-lf", "/bench\n", "command", "selected", "-" },
        { "terminal-crlf", "/bench import\r\n", "command", "named", "import" },
        { "unrelated", "please look at this", "ignore", NULL, NULL },
        { "embedded", "please /bench", "ignore", NULL, NULL },
        { "quoted", "> /bench", "ignore", NULL, NULL },
        { "shell", "/bench import; touch injected", "reject", NULL, NULL },
        { "substitution", "/bench $(touch injected)", "reject", NULL, NULL },
        { "extra-mode", "/bench compare full", "reject", NULL, NULL },
        { "multiline", "/bench import\n/bench full", "reject", NULL, NULL },
        { "extra-blank-line", "/bench\n\n", "reject", NULL, NULL },
        { "unknown", "/bench lexre", "reject", NULL, NULL },
        { "path", "/bench ../../secret", "reject", NULL, NULL },
    };
    for (size_t i = 0; i < sizeof(command_cases) / sizeof(command_cases[0]); i += 1)
    {
        const struct CommandCase* item = &command_cases[i];
        command_case(item->name, item->body, item->decision, item->mode, item->selector);
    }
    if (exists("injected"))
    {
        fail_fixture("a command body was executed");
    }
    checked();

    reset_policy();
    admission("exact-approved-head", "true");
    const char* permissions[] = { "read", "triage", "none" };
    for (size_t i = 0; i < 3; i += 1)
    {
        char name[64];
        format_text(name, sizeof(name), "requester-%s", permissions[i]);
        fact_case(name, "requester_permission", permissions[i]);
    }
    fact_case("foreign-repository", "repository_id", "1421805694");
    fact_case("fork", "head_repository_id", "7");
    fact_case("foreign-base", "base_repository_id", "7");
    fact_case("closed", "state", "closed");
    fact_case("draft", "draft", "true");
    fact_case("retarget", "base_ref", "another-branch");
    char number_text[64];
    format_text(number_text, sizeof(number_text), "%ld", policy_now - 7201);
    fact_case("expired", "requested_at", number_text);
    format_text(number_text, sizeof(number_text), "%ld", policy_now + 1);
    fact_case("future", "requested_at", number_text);
    char reviews[4096];
    char history[4096];
    char facts[4096];
    char decision[4096];
    format_text(reviews, sizeof(reviews), "%s/reviews.tsv", work);
    format_text(history, sizeof(history), "%s/history.tsv", work);
    format_text(facts, sizeof(facts), "%s/facts.tsv", work);
    format_text(decision, sizeof(decision), "%s/decision.txt", work);
    reset_policy();
    write_text(reviews, "");
    admission("absent-review", "false");
    reset_policy();
    if (!replace_substring_in_file(reviews, policy_head, policy_base))
    {
        fail_fixture("cannot retarget review");
    }
    admission("review-of-another-revision", "false");
    reset_policy();
    write_format(reviews, "1\t2\tAPPROVED\t%s\twrite\t%ld\tfalse\n", policy_head, policy_reviewed);
    admission("author-self-approval", "false");
    const char* review_states[] = { "DISMISSED", "COMMENTED", "CHANGES_REQUESTED" };
    for (size_t i = 0; i < 3; i += 1)
    {
        reset_policy();
        write_format(reviews, "1\t3\t%s\t%s\twrite\t%ld\tfalse\n", review_states[i], policy_head, policy_reviewed);
        char name[64];
        format_text(name, sizeof(name), "unapproved-%s", review_states[i]);
        admission(name, "false");
    }
    reset_policy();
    write_format(reviews, "1\t3\tAPPROVED\t%s\tread\t%ld\tfalse\n", policy_head, policy_reviewed);
    admission("reviewer-demoted", "false");
    reset_policy();
    write_format(reviews, "1\t3\tAPPROVED\t%s\twrite\t%ld\tfalse\n", policy_head, policy_requested + 1);
    admission("approval-after-request", "false");
    reset_policy();
    write_format(reviews, "1\t2\tCOMMENTED\t%s\twrite\t%ld\ttrue\n", policy_head, policy_reviewed);
    admission("exact-separate-author-attestation", "true");
    reset_policy();
    append_format(reviews, "2\t4\tCHANGES_REQUESTED\t%s\twrite\t%ld\tfalse\n", policy_head, policy_reviewed + 1);
    admission("outstanding-changes-requested", "false");
    reset_policy();
    append_format(reviews, "2\t3\tCHANGES_REQUESTED\t%s\twrite\t%ld\tfalse\n", policy_head, policy_reviewed + 1);
    admission("reviewer-retracted-approval", "false");
    reset_policy();
    write_format(history, "%s\t42\t100\tselected\t%ld\tpending\t%s\t%s\t%s\n", policy_key, policy_requested - 1, policy_head, policy_base, policy_selection);
    admission("duplicate-pending", "false");
    has(decision, "decision=duplicate", "identical pending work was not deduplicated");
    reset_policy();
    write_format(history, "%s\t42\t101\tselected\t%ld\tcompleted\t%s\t%s\t%s\n", policy_key, policy_requested, policy_head, policy_base, policy_selection);
    admission("replay-completed-comment", "false");
    reset_policy();
    change_fact("mode", "full");
    write_format(history, "%s\t42\t100\tfull\t%ld\tcompleted\t%s\t%s\t%s\n", policy_key, policy_requested - 60, policy_base, policy_base, policy_selection);
    admission("full-cooldown", "false");
    reset_policy();
    write_format(history, "%s\t42\t100\tselected\t%ld\trunning\t%s\t%s\t%s\n", policy_recipe, policy_requested - 1, policy_base, policy_base, policy_selection);
    admission("competing-request", "true");
    has(decision, "supersede=true", "different current request did not supersede obsolete work");
    reset_policy();
    write_format(history, "%s\t42\t102\tselected\t%ld\trunning\t%s\t%s\t%s\n", policy_recipe, policy_requested + 1, policy_head, policy_base, policy_selection);
    admission("delayed-older-command", "false");
    reset_policy();
    write_format(history, "%s\t42\t102\tselected\t%ld\tcompleted\t%s\t%s\t%s\n", policy_recipe, policy_requested, policy_head, policy_base, policy_selection);
    admission("same-second-older-command", "false");
    reset_policy();
    write_format(history, "%s\t42\t100\tselected\t%ld\tpending\t%s\t%s\t%s\n", policy_key, policy_now - 7201, policy_head, policy_base, policy_selection);
    admission("expired-orphan-recovered", "true");
    has(decision, "supersede=true", "expired orphan receipt permanently blocked a new explicit request");

    const char* revalidation_fields[] = { "head", "head_tree", "base", "base_tree", "controller", "recipe", "selection", "key", "base_ref" };
    for (size_t i = 0; i < 9; i += 1)
    {
        reset_policy();
        const char* field = revalidation_fields[i];
        const char* value = NULL;
        if (strcmp(field, "base_ref") == 0)
        {
            value = "other";
        }
        else if (strcmp(field, "recipe") == 0 || strcmp(field, "selection") == 0 || strcmp(field, "key") == 0)
        {
            value = "ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff";
        }
        else
        {
            value = "ffffffffffffffffffffffffffffffffffffffff";
        }
        change_fact(field, value);
        char command[8192];
        format_text(command, sizeof(command),
            "\"%s/bench\" current --request \"%s/pristine.tsv\" --facts \"%s/facts.tsv\" --reviews \"%s\" --now %ld --output \"%s/decision.txt\"",
            work, work, work, reviews, policy_now, work);
        must(sh("%s", command), field);
        char message[256];
        format_text(message, sizeof(message), "native revalidation accepted changed %s", field);
        has(decision, "admitted=false", message);
    }
    reset_policy();
    append_format(facts, "head\t%s\n", policy_base);
    char log_path[4096];
    format_text(log_path, sizeof(log_path), "%s/malformed.log", work);
    int status = sh("\"%s/bench\" admit --facts \"%s\" --reviews \"%s\" --history \"%s\" --now %ld --output \"%s\" > \"%s\" 2>&1",
        work, facts, reviews, history, policy_now, decision, log_path);
    if (status != 2)
    {
        fail_fixture("duplicate request fields were not malformed");
    }
    checked();
}


static char ctrl_dir[4096];
static char fixtures_dir[4096];
static char created_text[64];
static char review_time_text[64];
static char controller_sha[65];
static char head_sha[65];
static char base_sha[65];
static char head_tree_sha[65];
static char base_tree_sha[65];
static char probe_pin[256];
static const char fixed_now[] = "1796040000";

static void export_env(const char* name, const char* value)
{
    if (setenv(name, value, 1) != 0)
    {
        fail_fixture("cannot set environment");
    }
}

static const char fake_gh_script[] =
    "#!/usr/bin/env bash\n"
    "set -euo pipefail\n"
    "[[ \"$1\" == api ]] || { printf 'unexpected gh command\\n' >&2; exit 99; }\n"
    "shift\n"
    "method=GET\n"
    "endpoint=''\n"
    "input=''\n"
    "while [[ \"$#\" -gt 0 ]]; do\n"
    "    case \"$1\" in\n"
    "        -X|--method) method=$2; shift 2 ;;\n"
    "        --input) input=$2; shift 2 ;;\n"
    "        -H|--header) shift 2 ;;\n"
    "        --silent) shift ;;\n"
    "        -*) printf 'unexpected gh option: %s\\n' \"$1\" >&2; exit 99 ;;\n"
    "        *) [[ -z \"$endpoint\" ]] || { printf 'two gh endpoints\\n' >&2; exit 99; }; endpoint=$1; shift ;;\n"
    "    esac\n"
    "done\n"
    "printf '%s %s\\n' \"$method\" \"$endpoint\" >> \"$STATE/calls\"\n"
    "case \"$method $endpoint\" in\n"
    "    'GET repos/buster14a/buster/pulls/42')\n"
    "        count=$(( $(cat \"$STATE/pr-count\" 2>/dev/null || echo 0) + 1 ))\n"
    "        printf '%s\\n' \"$count\" > \"$STATE/pr-count\"\n"
    "        if [[ \"$CASE\" == api-failure ]]; then printf '{\"message\":\"unavailable\"}\\n'; exit 1; fi\n"
    "        case \"$CASE\" in\n"
    "            fork) jq '.head.repo.id=7' \"$FIXTURES/pr.json\" ;;\n"
    "            closed) jq '.state=\"closed\"' \"$FIXTURES/pr.json\" ;;\n"
    "            draft) jq '.draft=true' \"$FIXTURES/pr.json\" ;;\n"
    "            retarget) jq '.base.ref=\"other\"' \"$FIXTURES/pr.json\" ;;\n"
    "            changed-head)\n"
    "                if [[ \"$count\" -gt 1 ]]; then jq '.head.sha=.base.sha' \"$FIXTURES/pr.json\"; else cat \"$FIXTURES/pr.json\"; fi ;;\n"
    "            changed-base)\n"
    "                if [[ \"$count\" -gt 1 ]]; then jq '.base.sha=.head.sha' \"$FIXTURES/pr.json\"; else cat \"$FIXTURES/pr.json\"; fi ;;\n"
    "            queued-head) jq '.head.sha=.base.sha' \"$FIXTURES/pr.json\" ;;\n"
    "            queued-base) jq '.base.sha=.head.sha' \"$FIXTURES/pr.json\" ;;\n"
    "            admit-changed-head) jq '.head.sha=.base.sha' \"$FIXTURES/pr.json\" ;;\n"
    "            admit-changed-base) jq '.base.sha=.head.sha' \"$FIXTURES/pr.json\" ;;\n"
    "            *) cat \"$FIXTURES/pr.json\" ;;\n"
    "        esac ;;\n"
    "    'GET repos/buster14a/buster/issues/comments/101'|'GET repos/buster14a/buster/issues/comments/102')\n"
    "        case \"$CASE\" in\n"
    "            edited) jq '.updated_at=\"2026-11-30T15:00:00Z\"' \"$STATE/comment.json\" ;;\n"
    "            deleted) printf '{\"message\":\"Not Found\"}\\n'; exit 1 ;;\n"
    "            other-pr) jq '.issue_url=\"https://api.github.com/repos/buster14a/buster/issues/43\"' \"$STATE/comment.json\" ;;\n"
    "            changed-comment) jq '.body=\"/bench full\"' \"$STATE/comment.json\" ;;\n"
    "            *) cat \"$STATE/comment.json\" ;;\n"
    "        esac ;;\n"
    "    'GET repos/buster14a/buster/collaborators/'*'/permission')\n"
    "        permission=write\n"
    "        if [[ \"$CASE\" == unauthorized && \"$endpoint\" == */requester/permission ]]; then permission=read; fi\n"
    "        if [[ \"$CASE\" == demoted-reviewer && \"$endpoint\" == */reviewer/permission ]]; then permission=read; fi\n"
    "        jq -n --arg permission \"$permission\" '{permission:$permission}' ;;\n"
    "    'GET repos/buster14a/buster/pulls/42/reviews?'*)\n"
    "        case \"$CASE\" in\n"
    "            no-review) printf '[]\\n' ;;\n"
    "            stale-review) jq --arg base \"$BASE\" '.[0].commit_id=$base' \"$FIXTURES/reviews.json\" ;;\n"
    "            queued-head) jq --arg base \"$BASE\" '. += [.[0] | .id=2 | .user.id=4 | .user.login=\"another\" | .commit_id=$base]' \"$FIXTURES/reviews.json\" ;;\n"
    "            author-approval) jq '.[0].user={id:2,login:\"author\",type:\"User\"}' \"$FIXTURES/reviews.json\" ;;\n"
    "            attestation) jq '.[0].state=\"COMMENTED\" | .[0].user={id:2,login:\"author\",type:\"User\"} | .[0].body=(\"Reviewed for shared runner: \"+.[0].commit_id)' \"$FIXTURES/reviews.json\" ;;\n"
    "            weak-attestation) jq '.[0].state=\"COMMENTED\" | .[0].body=(\"Reviewed for shared runner: \"+.[0].commit_id+\"\\n\")' \"$FIXTURES/reviews.json\" ;;\n"
    "            changes-requested) jq '. += [.[0] | .id=2 | .user={id:4,login:\"another\",type:\"User\"} | .state=\"CHANGES_REQUESTED\"]' \"$FIXTURES/reviews.json\" ;;\n"
    "            *) cat \"$FIXTURES/reviews.json\" ;;\n"
    "        esac ;;\n"
    "    'GET repos/buster14a/buster/git/commits/'*)\n"
    "        if [[ \"${endpoint##*/}\" == \"$HEAD\" ]]; then cat \"$FIXTURES/head.json\";\n"
    "        elif [[ \"${endpoint##*/}\" == \"$BASE\" ]]; then cat \"$FIXTURES/base.json\";\n"
    "        else printf 'unrecognized immutable commit\\n' >&2; exit 99; fi ;;\n"
    "    'GET repos/buster14a/buster/issues/42/comments?'*) cat \"$STATE/comments.json\" ;;\n"
    "    'POST repos/buster14a/buster/issues/42/comments')\n"
    "        [[ -n \"$input\" && -f \"$input\" ]] || exit 99\n"
    "        cp \"$input\" \"$STATE/written.json\"\n"
    "        jq --arg created \"$CREATED\" '. + {id:9001,created_at:$created,updated_at:$created,user:{id:41898282,login:\"github-actions[bot]\",type:\"Bot\"},issue_url:\"https://api.github.com/repos/buster14a/buster/issues/42\"}' \"$input\" > \"$STATE/receipt.json\"\n"
    "        jq -s '.[0]+[.[1]]' \"$STATE/comments.json\" \"$STATE/receipt.json\" > \"$STATE/comments.tmp\"\n"
    "        mv \"$STATE/comments.tmp\" \"$STATE/comments.json\"\n"
    "        cat \"$STATE/receipt.json\" ;;\n"
    "    'PATCH repos/buster14a/buster/issues/comments/9001')\n"
    "        [[ -n \"$input\" && -f \"$input\" ]] || exit 99\n"
    "        cp \"$input\" \"$STATE/updated.json\"\n"
    "        jq --slurpfile update \"$input\" '.body=$update[0].body' \"$STATE/receipt.json\" > \"$STATE/receipt.tmp\"\n"
    "        mv \"$STATE/receipt.tmp\" \"$STATE/receipt.json\"\n"
    "        cat \"$STATE/receipt.json\" ;;\n"
    "    'GET repos/buster14a/buster/issues/comments/9001') cat \"$STATE/receipt.json\" ;;\n"
    "    'GET repos/buster14a/buster/actions/workflows/bench-request.yml') printf '{\"id\":1700}\\n' ;;\n"
    "    'GET repos/buster14a/buster/actions/runs/700/attempts/1')\n"
    "        case \"$CASE\" in\n"
    "            source-event) jq '.event=\"pull_request\"' \"$FIXTURES/dispatcher.json\" ;;\n"
    "            source-path) jq '.path=\".github/workflows/9700x.yml\"' \"$FIXTURES/dispatcher.json\" ;;\n"
    "            source-workflow) jq '.workflow_id=1701' \"$FIXTURES/dispatcher.json\" ;;\n"
    "            source-branch) jq '.head_branch=\"candidate\"' \"$FIXTURES/dispatcher.json\" ;;\n"
    "            source-repository) jq '.head_repository.id=7' \"$FIXTURES/dispatcher.json\" ;;\n"
    "            source-attempt) jq '.run_attempt=2' \"$FIXTURES/dispatcher.json\" ;;\n"
    "            source-sha) jq --arg sha \"$HEAD\" '.head_sha=$sha' \"$FIXTURES/dispatcher.json\" ;;\n"
    "            source-actor) jq '.actor.id=8' \"$FIXTURES/dispatcher.json\" ;;\n"
    "            source-failure) jq '.conclusion=\"failure\"' \"$FIXTURES/dispatcher.json\" ;;\n"
    "            no-request) jq '.conclusion=\"skipped\"' \"$FIXTURES/dispatcher.json\" ;;\n"
    "            *) cat \"$FIXTURES/dispatcher.json\" ;;\n"
    "        esac ;;\n"
    "    'GET repos/buster14a/buster/actions/runs/6990/attempts/1') jq '.id=6990' \"$FIXTURES/dispatcher.json\" ;;\n"
    "    'GET repos/buster14a/buster/actions/runs/700/artifacts?'*)\n"
    "        if [[ \"$CASE\" == missing-artifact ]]; then printf '{\"total_count\":0,\"artifacts\":[]}\\n'; exit 0; fi\n"
    "        jq -n --argjson size \"$(stat -c %s \"$STATE/request.zip\")\" '{total_count:1,artifacts:[{id:8001,name:\"bench-request-700-1\",size_in_bytes:$size,expired:false,workflow_run:{id:700}}]}' > \"$STATE/artifacts.json\"\n"
    "        case \"$CASE\" in\n"
    "            expired-artifact) jq '.artifacts[0].expired=true' \"$STATE/artifacts.json\" ;;\n"
    "            ambiguous-artifact) jq '.total_count=2 | .artifacts += [.artifacts[0] | .id=8002]' \"$STATE/artifacts.json\" ;;\n"
    "            wrong-run-artifact) jq '.artifacts[0].workflow_run.id=701' \"$STATE/artifacts.json\" ;;\n"
    "            *) cat \"$STATE/artifacts.json\" ;;\n"
    "        esac ;;\n"
    "    'GET repos/buster14a/buster/actions/artifacts/8001/zip') cat \"$STATE/request.zip\" ;;\n"
    "    'GET repos/buster14a/buster/actions/runs/6990/artifacts?'*)\n"
    "        jq -n --argjson size \"$(stat -c %s \"$STATE/old-request.zip\")\" '{total_count:1,artifacts:[{id:7999,name:\"bench-request-6990-1\",size_in_bytes:$size,expired:false,workflow_run:{id:6990}}]}' ;;\n"
    "    'GET repos/buster14a/buster/actions/artifacts/7999/zip') cat \"$STATE/old-request.zip\" ;;\n"
    "    'GET repos/buster14a/buster/issues/comments/9000') cat \"$STATE/older-receipt.json\" ;;\n"
    "    'GET repos/buster14a/buster/actions/runs/699')\n"
    "        path=.github/workflows/bench-run.yml\n"
    "        if [[ \"$CASE\" == older-nightly ]]; then path=.github/workflows/9700x.yml; fi\n"
    "        jq -n --arg path \"$path\" '{id:699,run_attempt:1,event:\"workflow_run\",path:$path,workflow_id:1701,\n"
    "            head_repository:{id:1421805693},repository:{id:1421805693},status:\"in_progress\",head_branch:\"main\",display_title:\"Bench request 6990\"}' ;;\n"
    "    'POST repos/buster14a/buster/actions/runs/699/cancel') printf '{}\\n' ;;\n"
    "    'GET repos/buster14a/buster/actions/workflows/bench-run.yml') printf '{\"id\":1701}\\n' ;;\n"
    "    'GET repos/buster14a/buster/actions/runs/701/attempts/1') cat \"$STATE/worker.json\" ;;\n"
    "    'GET repos/buster14a/buster/actions/runs/701/artifacts?'*)\n"
    "        if [[ \"$CASE\" == absent-evidence ]]; then printf '{\"total_count\":0,\"artifacts\":[]}\\n'; exit 0; fi\n"
    "        cat \"$STATE/result-artifacts.json\" ;;\n"
    "    'GET repos/buster14a/buster/actions/artifacts/8101/zip') cat \"$STATE/result.zip\" ;;\n"
    "    *) printf 'unexpected offline API call: %s %s\\n' \"$method\" \"$endpoint\" >&2; exit 99 ;;\n"
    "esac\n";

static void setup_api(void)
{
    format_text(ctrl_dir, sizeof(ctrl_dir), "%s/control", work);
    format_text(fixtures_dir, sizeof(fixtures_dir), "%s/api", work);
    export_env("W", work);
    export_env("R", root);
    export_env("CTRL", ctrl_dir);
    export_env("FX", fixtures_dir);
    must(sh("mkdir -p \"$W/bin\" \"$FX\""), "create fixture directories");
    must(sh("git -c init.templateDir= clone --shared --quiet --no-checkout \"$R\" \"$CTRL\""), "clone control");
    char* controller = cap("git -C \"$R\" rev-parse HEAD");
    must(sh("git -C \"$CTRL\" -c core.hooksPath=/dev/null checkout --quiet --detach %s", controller), "checkout controller");
    must(sh("git -C \"$CTRL\" update-ref refs/heads/main %s", controller), "set main ref");
    must(sh("cp \"$R/src/buster/tools/ci/bench-request-worker.c\" \"$CTRL/src/buster/tools/ci/bench-request-worker.c\""), "copy worker");
    must(sh("cp \"$R/src/buster/tools/ci/bench-run.c\" \"$CTRL/src/buster/tools/ci/bench-run.c\""), "copy bench-run.c");
    must(sh("cp \"$R/src/buster/tools/ci/bench-run-worker.c\" \"$CTRL/src/buster/tools/ci/bench-run-worker.c\""), "copy bench-run-worker.c");
    must(sh("cp \"$R/src/buster/tools/ci/bench.c\" \"$CTRL/src/buster/tools/ci/bench.c\""), "copy bench.c");
    must(sh("cp \"$R/src/buster/tools/ci/bench_test.c\" \"$CTRL/src/buster/tools/ci/bench_test.c\""), "copy bench_test.c");
    must(sh("cp \"$R\"/.github/workflows/bench-*.yml \"$CTRL/.github/workflows/\""), "copy bench workflows");
    must(sh("cp \"$R/src/buster/tools/ci/changes.c\" \"$CTRL/src/buster/tools/ci/changes.c\""), "copy changes.c");
    must(sh("cp \"$R/src/buster/tools/ci/moves.h\" \"$CTRL/src/buster/tools/ci/moves.h\""), "copy moves.h");
    must(sh("cp \"$R/.github/workflows/9700x.yml\" \"$CTRL/.github/workflows/9700x.yml\""), "copy 9700x workflow");
    must(sh("git -C \"$CTRL\" add src/buster/tools/ci/bench.c src/buster/tools/ci/bench_test.c src/buster/tools/ci/bench-request-worker.c src/buster/tools/ci/bench-run.c src/buster/tools/ci/bench-run-worker.c src/buster/tools/ci/changes.c src/buster/tools/ci/moves.h .github/workflows/bench-*.yml .github/workflows/9700x.yml"), "add controller files");
    char* controller_tree = cap("git -C \"$CTRL\" write-tree");
    char* committed = cap("GIT_AUTHOR_NAME=Fixture GIT_AUTHOR_EMAIL=fixture@example.invalid GIT_AUTHOR_DATE=\"@%ld +0000\" GIT_COMMITTER_NAME=Fixture GIT_COMMITTER_EMAIL=fixture@example.invalid GIT_COMMITTER_DATE=\"@%ld +0000\" git -C \"$CTRL\" commit-tree %s -p %s -m 'Offline pinned controller fixture'", policy_reviewed, policy_reviewed, controller_tree, controller);
    free(controller_tree);
    char* new_controller = cap("git -C \"$CTRL\" rev-parse %s", committed);
    free(committed);
    format_text(controller_sha, sizeof(controller_sha), "%s", new_controller);
    free(new_controller);
    free(controller);
    must(sh("git -C \"$CTRL\" -c core.hooksPath=/dev/null checkout --quiet --detach %s", controller_sha), "checkout pinned controller");
    must(sh("git -C \"$CTRL\" update-ref refs/heads/main %s", controller_sha), "update pinned main ref");
    format_text(base_sha, sizeof(base_sha), "%s", controller_sha);
    char* computed_base_tree = cap("git -C \"$CTRL\" rev-parse %s^{tree}", base_sha);
    format_text(base_tree_sha, sizeof(base_tree_sha), "%s", computed_base_tree);
    free(computed_base_tree);
    must(sh("GIT_INDEX_FILE=\"$W/fixture.index\" git -C \"$CTRL\" read-tree %s", base_sha), "read base tree");
    char* blob = cap("(cat \"$CTRL/src/buster/tools/dev/import_benchmark.c\"; printf '\\n// Offline request fixture.\\n') | git -C \"$CTRL\" hash-object -w --stdin");
    must(sh("GIT_INDEX_FILE=\"$W/fixture.index\" git -C \"$CTRL\" update-index --cacheinfo 100644,%s,src/buster/tools/dev/import_benchmark.c", blob), "update fixture index");
    free(blob);
    char* computed_head_tree = cap("GIT_INDEX_FILE=\"$W/fixture.index\" git -C \"$CTRL\" write-tree");
    format_text(head_tree_sha, sizeof(head_tree_sha), "%s", computed_head_tree);
    free(computed_head_tree);
    char* new_head = cap("GIT_AUTHOR_NAME=Fixture GIT_AUTHOR_EMAIL=fixture@example.invalid GIT_AUTHOR_DATE=\"@%ld +0000\" GIT_COMMITTER_NAME=Fixture GIT_COMMITTER_EMAIL=fixture@example.invalid GIT_COMMITTER_DATE=\"@%ld +0000\" git -C \"$CTRL\" commit-tree %s -p %s -m 'Offline benchmark request fixture'", policy_reviewed, policy_reviewed, head_tree_sha, base_sha);
    format_text(head_sha, sizeof(head_sha), "%s", new_head);
    free(new_head);
    must(sh("git -C \"$CTRL\" update-ref refs/heads/candidate %s", head_sha), "update candidate ref");
    must(sh("cc -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing \"$CTRL/src/buster/tools/ci/bench-request-worker.c\" -o \"$CTRL/src/buster/tools/ci/bench-request-worker\""), "compile worker fixture");
    char* created = cap("date -u -d \"@%ld\" '+%%Y-%%m-%%dT%%H:%%M:%%SZ'", policy_requested);
    char* reviewed_iso = cap("date -u -d \"@%ld\" '+%%Y-%%m-%%dT%%H:%%M:%%SZ'", policy_reviewed);
    format_text(created_text, sizeof(created_text), "%s", created);
    format_text(review_time_text, sizeof(review_time_text), "%s", reviewed_iso);
    free(created);
    free(reviewed_iso);
    export_env("CREATED", created_text);
    export_env("REVIEW_TIME", review_time_text);
    export_env("CONTROLLER", controller_sha);
    export_env("HEAD", head_sha);
    export_env("BASE", base_sha);
    export_env("HEAD_TREE", head_tree_sha);
    export_env("BASE_TREE", base_tree_sha);
    export_env("GITHUB_REPOSITORY", "buster14a/buster");
    char gh_path[4096];
    char bench_path[4096];
    format_text(gh_path, sizeof(gh_path), "%s/bin/gh", work);
    format_text(bench_path, sizeof(bench_path), "%s/bench", work);
    export_env("BENCH_GH", gh_path);
    export_env("BENCH_TOOL", bench_path);
    export_env("BENCH_REMOTE", ctrl_dir);
    char gh_file[4096];
    format_text(gh_file, sizeof(gh_file), "%s", gh_path);
    if (!write_text(gh_file, fake_gh_script) || chmod(gh_file, 0755) != 0)
    {
        fail_fixture("cannot write fake gh");
    }
    must(sh("jq -n --arg created \"$CREATED\" '{action:\"created\",repository:{id:1421805693,full_name:\"buster14a/buster\",default_branch:\"main\"},\n"
        "    issue:{number:42,state:\"open\",pull_request:{url:\"https://api.github.com/repos/buster14a/buster/pulls/42\"}},\n"
        "    comment:{id:101,user:{id:1,login:\"requester\",type:\"User\"},body:\"/bench import\",created_at:$created,updated_at:$created}}' > \"$FX/event.json\""), "write event fixture");
    must(sh("jq '.comment + {issue_url:\"https://api.github.com/repos/buster14a/buster/issues/42\"}' \"$FX/event.json\" > \"$FX/comment.json\""), "write comment fixture");
    must(sh("jq -n --arg head \"$HEAD\" --arg base \"$BASE\" '{number:42,state:\"open\",draft:false,user:{id:2,login:\"author\",type:\"User\"},\n"
        "    head:{sha:$head,ref:\"candidate\",repo:{id:1421805693,full_name:\"buster14a/buster\"}},\n"
        "    base:{sha:$base,ref:\"main\",repo:{id:1421805693,full_name:\"buster14a/buster\"}}}' > \"$FX/pr.json\""), "write pr fixture");
    must(sh("jq -n --arg head \"$HEAD\" --arg submitted \"$REVIEW_TIME\" '[{id:1,user:{id:3,login:\"reviewer\",type:\"User\"},\n"
        "    state:\"APPROVED\",commit_id:$head,submitted_at:$submitted,body:\"Reviewed.\"}]' > \"$FX/reviews.json\""), "write reviews fixture");
    must(sh("jq -n --arg sha \"$HEAD\" --arg tree \"$HEAD_TREE\" --arg base \"$BASE\" '{sha:$sha,tree:{sha:$tree},parents:[{sha:$base}]}' > \"$FX/head.json\""), "write head fixture");
    must(sh("jq -n --arg sha \"$BASE\" --arg tree \"$BASE_TREE\" '{sha:$sha,tree:{sha:$tree},parents:[]}' > \"$FX/base.json\""), "write base fixture");
    must(sh("jq -n --arg sha \"$CONTROLLER\" --arg created \"$CREATED\" '{id:700,run_attempt:1,event:\"issue_comment\",workflow_id:1700,status:\"completed\",conclusion:\"success\",created_at:$created,\n"
        "    head_sha:$sha,head_branch:\"main\",head_repository:{id:1421805693,full_name:\"buster14a/buster\"},\n"
        "    repository:{id:1421805693,full_name:\"buster14a/buster\"},path:\".github/workflows/bench-request.yml\",actor:{id:1,login:\"requester\"}}' > \"$FX/dispatcher.json\""), "write dispatcher fixture");
    {
        char comments_fixture[4096];
        format_text(comments_fixture, sizeof(comments_fixture), "%s/comments.json", fixtures_dir);
        write_text(comments_fixture, "[]\n");
    }
}

static void prepare_worker_env(const char* state, const char* case_name, const char* event_name, const char* event_path, const char* now_text, const char* sha, const char* run_id, const char* outputs, const char* summary, const char* pin)
{
    export_env("CASE", case_name);
    export_env("STATE", state);
    export_env("FIXTURES", fixtures_dir);
    export_env("HEAD", head_sha);
    export_env("BASE", base_sha);
    export_env("CREATED", created_text);
    export_env("BENCH_NOW", now_text);
    export_env("GITHUB_REPOSITORY", "buster14a/buster");
    export_env("GITHUB_EVENT_NAME", event_name);
    export_env("GITHUB_EVENT_PATH", event_path);
    export_env("GITHUB_SHA", sha);
    if (run_id != NULL)
    {
        export_env("GITHUB_RUN_ID", run_id);
    }
    else
    {
        (void)unsetenv("GITHUB_RUN_ID");
    }
    export_env("GITHUB_RUN_ATTEMPT", "1");
    export_env("GITHUB_OUTPUT", outputs);
    export_env("GITHUB_STEP_SUMMARY", summary);
    if (pin != NULL)
    {
        export_env("BENCH_PROBE_PIN", pin);
    }
    else
    {
        (void)unsetenv("BENCH_PROBE_PIN");
    }
}

static int invoke_worker_format(const char* log_path, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    char* args = NULL;
    int size = vasprintf(&args, format, arguments);
    va_end(arguments);
    int status = 1;
    if (size >= 0 && args != NULL)
    {
        char command[16384];
        format_text(command, sizeof(command), "\"%s/src/buster/tools/ci/bench-request-worker\" %s > \"%s\" 2>&1", ctrl_dir, args, log_path);
        status = sh("%s", command);
    }
    free(args);
    return status;
}

static void run_probe_and_requests(void)
{
    char probe_dir[4096];
    char probe_log[4096];
    char probe_outputs[4096];
    char probe_summary[4096];
    char probe_event[4096];
    char probe_comment[4096];
    char probe_receipt[4096];
    char probe_calls[4096];
    char probe_comments[4096];
    format_text(probe_dir, sizeof(probe_dir), "%s/probe", work);
    must(sh("mkdir -p \"%s\"", probe_dir), "create probe directory");
    char fixtures_comment[4096];
    char fixtures_event[4096];
    char fixtures_comments[4096];
    format_text(fixtures_comment, sizeof(fixtures_comment), "%s/comment.json", fixtures_dir);
    format_text(fixtures_event, sizeof(fixtures_event), "%s/event.json", fixtures_dir);
    format_text(fixtures_comments, sizeof(fixtures_comments), "%s/comments.json", fixtures_dir);
    format_text(probe_comment, sizeof(probe_comment), "%s/comment.json", probe_dir);
    must(copy_file(fixtures_comment, probe_comment) ? 0 : 1, "copy probe comment");
    format_text(probe_log, sizeof(probe_log), "%s/log", probe_dir);
    format_text(probe_outputs, sizeof(probe_outputs), "%s/outputs", probe_dir);
    format_text(probe_summary, sizeof(probe_summary), "%s/summary", probe_dir);
    format_text(probe_event, sizeof(probe_event), "%s/event.json", probe_dir);
    format_text(probe_receipt, sizeof(probe_receipt), "%s/receipt.json", probe_dir);
    format_text(probe_calls, sizeof(probe_calls), "%s/calls", probe_dir);
    format_text(probe_comments, sizeof(probe_comments), "%s/comments.json", probe_dir);
    char probe_out[4096];
    format_text(probe_out, sizeof(probe_out), "%s/out", probe_dir);
    prepare_worker_env(probe_dir, "complete", "issue_comment", fixtures_event, fixed_now, controller_sha, NULL, probe_outputs, probe_summary, NULL);
    int status = invoke_worker_format(probe_log, "probe \"%s\"", probe_out);
    if (status != 0)
    {
        show_file(probe_log);
        fail_fixture("probe failed");
    }
    has(probe_outputs, "eligible=true", "reviewed PR was not eligible in the probe");
    char* pin = cap("sed -n 's/^revision_pin=//p' \"%s\"", probe_outputs);
    bool pin_ok = strlen(pin) > 65 && strncmp(pin, fixed_now, strlen(fixed_now)) == 0 && pin[strlen(fixed_now)] == ':';
    const char* hex = pin + strlen(fixed_now) + 1;
    for (size_t i = 0; pin_ok && i < 64; i += 1)
    {
        pin_ok = (hex[i] >= '0' && hex[i] <= '9') || (hex[i] >= 'a' && hex[i] <= 'f');
    }
    pin_ok = pin_ok && strlen(hex) == 64;
    if (!pin_ok)
    {
        free(pin);
        fail_fixture("probe did not pin the observed revision and time");
    }
    format_text(probe_pin, sizeof(probe_pin), "%s", pin);
    free(pin);
    checked();
}

static void request_state_paths(const char* name, char* state, size_t state_size, char* calls, size_t calls_size, char* outputs, size_t outputs_size, char* summary, size_t summary_size, char* log, size_t log_size)
{
    format_text(state, state_size, "%s/request-%s", work, name);
    format_text(calls, calls_size, "%s/calls", state);
    format_text(outputs, outputs_size, "%s/outputs", state);
    format_text(summary, summary_size, "%s/summary", state);
    format_text(log, log_size, "%s/log", state);
}

static void request_case(const char* name, bool accepted, int expected, const char* body, long comment_id)
{
    char state[4096];
    char calls[4096];
    char outputs[4096];
    char summary[4096];
    char log[4096];
    request_state_paths(name, state, sizeof(state), calls, sizeof(calls), outputs, sizeof(outputs), summary, sizeof(summary), log, sizeof(log));
    must(sh("mkdir -p \"%s\"", state), "create request state");
    write_text(calls, "");
    write_text(outputs, "");
    write_text(summary, "");
    char event[4096];
    char comment[4096];
    char comments[4096];
    char out[4096];
    format_text(event, sizeof(event), "%s/event.json", state);
    format_text(comment, sizeof(comment), "%s/comment.json", state);
    format_text(comments, sizeof(comments), "%s/comments.json", state);
    format_text(out, sizeof(out), "%s/out", state);
    char comment_text[64];
    format_text(comment_text, sizeof(comment_text), "%ld", comment_id);
    export_env("BODY", body);
    export_env("COMMENT_ID", comment_text);
    must(sh("jq --arg body \"$BODY\" --argjson comment \"$COMMENT_ID\" '.comment.body=$body | .comment.id=$comment' \"$FX/event.json\" > \"%s\"", event), "request event fixture");
    must(sh("jq '.comment + {issue_url:\"https://api.github.com/repos/buster14a/buster/issues/42\"}' \"%s\" > \"%s\"", event, comment), "request comment fixture");
    char fixtures_comments_path[4096];
    format_text(fixtures_comments_path, sizeof(fixtures_comments_path), "%s/comments.json", fixtures_dir);
    must(copy_file(fixtures_comments_path, comments) ? 0 : 1, "copy comments fixture");
    char now_text[64];
    format_text(now_text, sizeof(now_text), "%ld", policy_now + 5);
    prepare_worker_env(state, name, "issue_comment", event, now_text, controller_sha, "700", outputs, summary, probe_pin);
    int status = invoke_worker_format(log, "request \"%s\"", out);
    if (status != expected)
    {
        show_file(log);
        fail_fixture("%s: exit %d, expected %d", name, status, expected);
    }
    checked();
    if (accepted)
    {
        char message[256];
        format_text(message, sizeof(message), "%s: approved request not admitted", name);
        has(outputs, "accepted=true", message);
        char request_file[4096];
        char origin_file[4096];
        char receipt_file[4096];
        format_text(request_file, sizeof(request_file), "%s/request/request.tsv", out);
        format_text(origin_file, sizeof(origin_file), "%s/request/origin.tsv", out);
        format_text(receipt_file, sizeof(receipt_file), "%s/receipt.json", state);
        if (!nonempty(request_file) || !nonempty(origin_file) || !nonempty(receipt_file))
        {
            fail_fixture("%s: missing immutable request/receipt", name);
        }
        char expected_line[128];
        format_text(expected_line, sizeof(expected_line), "resolved_at\t%ld", policy_now);
        format_text(message, sizeof(message), "%s: request lost the probe time", name);
        has(origin_file, expected_line, message);
        checked();
    }
    else
    {
        char request_dir[4096];
        format_text(request_dir, sizeof(request_dir), "%s/request", out);
        if (sh("grep -Fx 'accepted=true' \"%s\" > /dev/null 2>&1", outputs) == 0 || is_dir(request_dir))
        {
            fail_fixture("%s: denied request was published", name);
        }
        checked();
    }
    if (sh("grep -E '^(POST|PATCH|DELETE) .*actions/' \"%s\" > /dev/null 2>&1", calls) == 0)
    {
        fail_fixture("%s: request allocated or altered an Actions run", name);
    }
    checked();
}

static void check_written_explanation(const char* name)
{
    char state[4096];
    format_text(state, sizeof(state), "%s/request-%s", work, name);
    char written[4096];
    format_text(written, sizeof(written), "%s/written.json", state);
    if (!nonempty(written))
    {
        fail_fixture("%s: denied request had no explanation", name);
    }
    checked();
}

// A commit of the control repository like COMMIT, on PARENT or on nothing, and without the map of #6269's move if `before`.
static char* moved_or_not(const char* commit, const char* parent, bool before)
{
    must(sh("GIT_INDEX_FILE=\"$W/move.index\" git -C \"$CTRL\" read-tree %s", commit), "read a tree");
    must(before ? sh("GIT_INDEX_FILE=\"$W/move.index\" git -C \"$CTRL\" rm -q --cached src/buster/tools/ci/restructure.map") : 0, "take the map away");
    char* tree = cap("GIT_INDEX_FILE=\"$W/move.index\" git -C \"$CTRL\" write-tree");
    char* made = cap("GIT_AUTHOR_NAME=Fixture GIT_AUTHOR_EMAIL=fixture@example.invalid GIT_COMMITTER_NAME=Fixture GIT_COMMITTER_EMAIL=fixture@example.invalid git -C \"$CTRL\" commit-tree %s %s %s -m move",
        tree, parent != NULL ? "-p" : "", parent != NULL ? parent : "");
    free(tree);
    return made;
}

// A branch that hasn't come over the move, one whose base alone is older, and one that went back behind it: each is refused, with the way over. The same
// commits with the map are accepted.
static void before_move_cases(void)
{
    static const char* const names[] = { "before-move", "base-before-move", "head-before-move", "after-move" };
    static const bool before[][2] = { { true, true }, { true, false }, { false, true }, { false, false } };
    const char* const now[2] = { base_sha, head_sha };
    const char* const now_trees[2] = { base_tree_sha, head_tree_sha };
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i += 1)
    {
        char kept[2][sizeof(head_sha)];
        char kept_trees[2][sizeof(head_tree_sha)];
        char* base = moved_or_not(base_sha, NULL, before[i][0]);
        char* head = moved_or_not(head_sha, base, before[i][1]);
        char* const made[2] = { base, head };
        char* const made_trees[2] = { cap("git -C \"$CTRL\" rev-parse %s^{tree}", base), cap("git -C \"$CTRL\" rev-parse %s^{tree}", head) };
        must(sh("rm -rf \"$W/api-kept\" && cp -r \"$FX\" \"$W/api-kept\""), "keep the fixtures");
        for (size_t side = 0; side < 2; side += 1)
        {
            format_text(kept[side], sizeof(kept[side]), "%s", now[side]);
            format_text(kept_trees[side], sizeof(kept_trees[side]), "%s", now_trees[side]);
            must(sh("sed -i 's/%s/%s/g; s/%s/%s/g' \"$FX/pr.json\" \"$FX/reviews.json\" \"$FX/head.json\" \"$FX/base.json\"", now[side], made[side], now_trees[side], made_trees[side]), "name the older revision");
        }
        format_text(base_sha, sizeof(base_sha), "%s", made[0]);
        format_text(head_sha, sizeof(head_sha), "%s", made[1]);
        char pin[sizeof(probe_pin)];
        format_text(pin, sizeof(pin), "%s", probe_pin);
        must(sh("rm -rf \"$W/probe\""), "take the last probe away");
        run_probe_and_requests();
        const bool accepted = !before[i][0] && !before[i][1];
        request_case(names[i], accepted, 0, "/bench import", 101);
        format_text(probe_pin, sizeof(probe_pin), "%s", pin);
        char written[4096];
        format_text(written, sizeof(written), "%s/request-%s/written.json", work, names[i]);
        if (!accepted && sh("jq -e '.body | contains(\"restructure merge origin/main\")' \"%s\" > /dev/null", written) != 0)
        {
            fail_fixture("%s: a branch from before the move isn't told how to come over it", names[i]);
        }
        checked();
        format_text(base_sha, sizeof(base_sha), "%s", kept[0]);
        format_text(head_sha, sizeof(head_sha), "%s", kept[1]);
        must(sh("rm -rf \"$FX\" && mv \"$W/api-kept\" \"$FX\""), "put the fixtures back");
        for (size_t side = 0; side < 2; side += 1)
        {
            free(made[side]);
            free(made_trees[side]);
        }
    }
}

static void run_requests(void)
{
    request_case("complete", true, 0, "/bench import", 101);
    request_case("attestation", true, 0, "/bench import", 101);
    const char* denied[] = { "unauthorized", "fork", "closed", "draft", "retarget", "no-review", "stale-review", "author-approval", "weak-attestation", "changes-requested", "demoted-reviewer" };
    for (size_t i = 0; i < sizeof(denied) / sizeof(denied[0]); i += 1)
    {
        request_case(denied[i], false, 0, "/bench import", 101);
        check_written_explanation(denied[i]);
    }
    const char* errors[] = { "edited", "other-pr", "changed-comment", "changed-head", "changed-base", "api-failure" };
    for (size_t i = 0; i < sizeof(errors) / sizeof(errors[0]); i += 1)
    {
        request_case(errors[i], false, 1, "/bench import", 101);
    }
    const char* stale_names[] = { "queued-head", "queued-base" };
    for (size_t i = 0; i < 2; i += 1)
    {
        request_case(stale_names[i], false, 0, "/bench import", 101);
        char written[4096];
        format_text(written, sizeof(written), "%s/request-%s/written.json", work, stale_names[i]);
        if (sh("jq -e '.body | contains(\"became stale before admission\")' \"%s\" > /dev/null", written) != 0)
        {
            fail_fixture("%s: changed pin had no stale explanation", stale_names[i]);
        }
        checked();
    }
    before_move_cases();
    request_case("typo", false, 0, "/bench lexre", 101);
    char typo_written[4096];
    format_text(typo_written, sizeof(typo_written), "%s/request-typo/written.json", work);
    if (!nonempty(typo_written))
    {
        fail_fixture("an unknown selector had no helpful reply");
    }
    checked();
    request_case("unrelated", false, 0, "ordinary discussion", 101);
    char unrelated_calls[4096];
    format_text(unrelated_calls, sizeof(unrelated_calls), "%s/request-unrelated/calls", work);
    if (nonempty(unrelated_calls))
    {
        fail_fixture("ordinary discussion reached API admission");
    }
    checked();
    char fixtures_comments_path[4096];
    format_text(fixtures_comments_path, sizeof(fixtures_comments_path), "%s/comments.json", fixtures_dir);
    must(sh("jq -s '.' \"%s/request-complete/receipt.json\" > \"%s\"", work, fixtures_comments_path), "seed comments fixture");
    request_case("replay", false, 0, "/bench import", 101);
    request_case("duplicate", false, 0, "/bench import", 102);
    must(sh("jq '.[0].user={id:5,login:\"impostor\",type:\"User\"}' \"%s\" > \"%s.tmp\" && mv \"%s.tmp\" \"%s\"", fixtures_comments_path, fixtures_comments_path, fixtures_comments_path, fixtures_comments_path), "forge comments fixture");
    request_case("forged-receipt", true, 0, "/bench import", 101);
    write_text(fixtures_comments_path, "[]\n");
}

static bool file_contains(const char* path, const char* needle)
{
    char* data = read_text(path);
    bool found = data != NULL && strstr(data, needle) != NULL;
    free(data);
    return found;
}

static void pack_request(const char* state)
{
    char zip_path[4096];
    format_text(zip_path, sizeof(zip_path), "%s/request.zip", state);
    (void)sh("rm -f \"%s\"", zip_path);
    must(sh("cd \"%s/payload\" && zip -q \"%s\" request.tsv selection.txt files.txt origin.tsv", state, zip_path), "pack request");
}

static void admit_case(const char* name, bool expected)
{
    char state[4096];
    char calls[4096];
    char outputs[4096];
    char summary[4096];
    char log_path[4096];
    format_text(state, sizeof(state), "%s/admit-%s", work, name);
    format_text(calls, sizeof(calls), "%s/calls", state);
    format_text(outputs, sizeof(outputs), "%s/outputs", state);
    format_text(summary, sizeof(summary), "%s/summary", state);
    format_text(log_path, sizeof(log_path), "%s/log", state);
    must(sh("mkdir -p \"%s\"", state), "create admit state");
    write_text(calls, "");
    write_text(outputs, "");
    write_text(summary, "");
    export_env("STATE", state);
    char fixtures_comment[4096];
    char fixtures_event[4096];
    char fixtures_comments[4096];
    format_text(fixtures_comment, sizeof(fixtures_comment), "%s/comment.json", fixtures_dir);
    format_text(fixtures_event, sizeof(fixtures_event), "%s/event.json", fixtures_dir);
    format_text(fixtures_comments, sizeof(fixtures_comments), "%s/comments.json", fixtures_dir);
    char state_comment[4096];
    char state_receipt[4096];
    char state_comments[4096];
    format_text(state_comment, sizeof(state_comment), "%s/comment.json", state);
    format_text(state_receipt, sizeof(state_receipt), "%s/receipt.json", state);
    format_text(state_comments, sizeof(state_comments), "%s/comments.json", state);
    must(copy_file(fixtures_comment, state_comment) ? 0 : 1, "copy admit comment");
    char complete_receipt[4096];
    format_text(complete_receipt, sizeof(complete_receipt), "%s/request-complete/receipt.json", work);
    must(copy_file(complete_receipt, state_receipt) ? 0 : 1, "copy admit receipt");
    must(sh("jq -s '.' \"%s\" > \"%s\"", state_receipt, state_comments), "build admit comments");
    must(sh("cp -R \"%s/request-complete/out/request\" \"%s/payload\"", work, state), "copy admit payload");
    if (strcmp(name, "bad-origin") == 0)
    {
        must(sh("sed -i 's/^dispatcher_run\t700$/dispatcher_run\t701/' \"%s/payload/origin.tsv\"", state), "mutate bad-origin");
    }
    else if (strcmp(name, "bad-request") == 0)
    {
        must(sh("sed -i \"s/$HEAD/$BASE/\" \"%s/payload/request.tsv\"", state), "mutate bad-request");
    }
    else if (strcmp(name, "bad-selection") == 0)
    {
        append_text((format_text(state_comment, sizeof(state_comment), "%s/payload/selection.txt", state), state_comment), "measure=all\n");
    }
    else if (strcmp(name, "bad-recipe") == 0)
    {
        must(sh("sed -i 's/^recipe\t.*/recipe\tffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff/' \"%s/payload/request.tsv\"", state), "mutate bad-recipe");
        char request_file[4096];
        char origin_file[4096];
        format_text(request_file, sizeof(request_file), "%s/payload/request.tsv", state);
        format_text(origin_file, sizeof(origin_file), "%s/payload/origin.tsv", state);
        char* digest = cap("sha256sum \"%s\" | cut -d' ' -f1", request_file);
        must(sh("sed -i 's/^request_sha256.*/request_sha256\t%s/' \"%s\"", digest, origin_file), "update bad-recipe digest");
        free(digest);
    }
    else if (strcmp(name, "oversized-member") == 0)
    {
        must(sh("truncate -s 262145 \"%s/payload/files.txt\"", state), "mutate oversized-member");
    }
    else if (strcmp(name, "fake-receipt") == 0)
    {
        must(sh("jq '.user={id:8,login:\"impostor\",type:\"User\"}' \"%s\" > \"%s.tmp\" && mv \"%s.tmp\" \"%s\"", state_receipt, state_receipt, state_receipt, state_receipt), "mutate fake-receipt");
    }
    else if (strcmp(name, "another-receipt") == 0)
    {
        must(sh("jq '.issue_url=\"https://api.github.com/repos/buster14a/buster/issues/43\"' \"%s\" > \"%s.tmp\" && mv \"%s.tmp\" \"%s\"", state_receipt, state_receipt, state_receipt, state_receipt), "mutate another-receipt");
    }
    else if (strcmp(name, "newer-request") == 0)
    {
        char requested_text[64];
        char newer_text[64];
        format_text(requested_text, sizeof(requested_text), "%ld", policy_requested);
        format_text(newer_text, sizeof(newer_text), "%ld", policy_requested + 1);
        export_env("REQUESTED", requested_text);
        export_env("NEWER", newer_text);
        must(sh("jq --arg epoch \"$REQUESTED\" --arg newer \"$NEWER\" '. += [.[0] | .id=9002 | .body |= (gsub(\"\\\\t101\\\\t\";\"\\t102\\t\") | gsub(\"\\\\t\"+$epoch+\"\\\\t\";\"\\t\"+$newer+\"\\t\"))]' \"%s\" > \"%s.tmp\" && mv \"%s.tmp\" \"%s\"", state_comments, state_comments, state_comments, state_comments), "mutate newer-request");
    }
    pack_request(state);
    if (strcmp(name, "extra-member") == 0)
    {
        char extra[4096];
        format_text(extra, sizeof(extra), "%s/payload/extra", state);
        write_text(extra, "untrusted\n");
        must(sh("cd \"%s/payload\" && zip -q \"%s/request.zip\" extra", state, state), "add extra member");
    }
    else if (strcmp(name, "duplicate-member") == 0)
    {
        must(sh("cp \"%s/payload/request.tsv\" \"%s/payload/request.xsv\" && (cd \"%s/payload\" && zip -q \"%s/request.zip\" request.xsv)", state, state, state, state), "add duplicate member");
        must(sh("LC_ALL=C sed -i 's/request.xsv/request.tsv/g' \"%s/request.zip\"", state), "rename duplicate member");
    }
    else if (strcmp(name, "traversal-member") == 0)
    {
        char traversal[4096];
        format_text(traversal, sizeof(traversal), "%s/traversal", state);
        write_text(traversal, "untrusted\n");
        must(sh("cd \"%s/payload\" && zip -q \"%s/request.zip\" ../traversal", state, state), "add traversal member");
    }
    char out[4096];
    format_text(out, sizeof(out), "%s/out", state);
    prepare_worker_env(state, name, "workflow_run", fixtures_event, fixed_now, controller_sha, "701", outputs, summary, NULL);
    int status = invoke_worker_format(log_path, "admit \"%s\" 700 1", out);
    if (file_contains(log_path, "unexpected offline API call:"))
    {
        show_file(log_path);
        fail_fixture("%s: fixture is missing an API boundary", name);
    }
    if (expected)
    {
        if (status != 0)
        {
            show_file(log_path);
            fail_fixture("%s: admission failed with %d", name, status);
        }
        char message[256];
        format_text(message, sizeof(message), "%s: valid immutable request was not admitted", name);
        has(outputs, "admitted=true", message);
        char matrix_path[4096];
        format_text(matrix_path, sizeof(matrix_path), "%s/matrix.json", out);
        if (!nonempty(matrix_path))
        {
            fail_fixture("%s: admitted without a selection plan", name);
        }
        if (sh("jq -e '(.include | type == \"array\") and (.include | length) > 0' \"%s\" > /dev/null", matrix_path) != 0)
        {
            fail_fixture("%s: no native groups", name);
        }
        checked();
    }
    else
    {
        char matrix_path[4096];
        format_text(matrix_path, sizeof(matrix_path), "%s/matrix.json", out);
        if (sh("grep -Fx 'admitted=true' \"%s\" > /dev/null 2>&1", outputs) == 0 || exists(matrix_path))
        {
            show_file(log_path);
            fail_fixture("%s: untrusted/stale request was admitted", name);
        }
        checked();
    }
    if (sh("grep -E '^(POST|PATCH|DELETE) ' \"%s\" > /dev/null 2>&1", calls) == 0)
    {
        fail_fixture("%s: read-only admission wrote to GitHub", name);
    }
    checked();
}

static void run_admit_cases(void)
{
    admit_case("complete", true);
    const char* false_names[] = {
        "source-event", "source-path", "source-workflow", "source-branch", "source-repository", "source-attempt",
        "source-sha", "source-actor", "source-failure", "missing-artifact", "expired-artifact", "ambiguous-artifact",
        "wrong-run-artifact", "bad-origin", "bad-request", "bad-selection", "bad-recipe", "extra-member",
        "duplicate-member", "traversal-member", "oversized-member", "fake-receipt", "another-receipt",
        "admit-changed-head", "admit-changed-base", "closed", "draft", "fork", "retarget", "no-review",
        "demoted-reviewer", "newer-request"
    };
    for (size_t i = 0; i < sizeof(false_names) / sizeof(false_names[0]); i += 1)
    {
        admit_case(false_names[i], false);
    }
}

static void worker_stage(const char* name, const char* operation, bool expected)
{
    char state[4096];
    char calls[4096];
    char outputs[4096];
    char summary[4096];
    char log_path[4096];
    format_text(state, sizeof(state), "%s/%s-%s", work, operation, name);
    format_text(calls, sizeof(calls), "%s/calls", state);
    format_text(outputs, sizeof(outputs), "%s/outputs", state);
    format_text(summary, sizeof(summary), "%s/summary", state);
    format_text(log_path, sizeof(log_path), "%s/log", state);
    must(sh("mkdir -p \"%s\"", state), "create worker state");
    write_text(calls, "");
    write_text(outputs, "");
    write_text(summary, "");
    export_env("STATE", state);
    char fixtures_comment[4096];
    char fixtures_event[4096];
    format_text(fixtures_comment, sizeof(fixtures_comment), "%s/comment.json", fixtures_dir);
    format_text(fixtures_event, sizeof(fixtures_event), "%s/event.json", fixtures_dir);
    char state_comment[4096];
    char state_receipt[4096];
    char state_comments[4096];
    format_text(state_comment, sizeof(state_comment), "%s/comment.json", state);
    format_text(state_receipt, sizeof(state_receipt), "%s/receipt.json", state);
    format_text(state_comments, sizeof(state_comments), "%s/comments.json", state);
    must(copy_file(fixtures_comment, state_comment) ? 0 : 1, "copy worker comment");
    char complete_receipt[4096];
    format_text(complete_receipt, sizeof(complete_receipt), "%s/request-complete/receipt.json", work);
    must(copy_file(complete_receipt, state_receipt) ? 0 : 1, "copy worker receipt");
    must(sh("cp -R \"%s/request-complete/out/request\" \"%s/payload\"", work, state), "copy worker payload");
    pack_request(state);
    if (strcmp(operation, "preflight") == 0 || strcmp(name, "another-worker") == 0)
    {
        const char* bound = strcmp(name, "another-worker") == 0 ? "702" : "701";
        export_env("BOUND", bound);
        must(sh("jq --arg bound \"$BOUND\" '.body += (\"\\n<!-- buster-bench-worker\\t\"+$bound+\" -->\\n\")' \"%s\" > \"%s.tmp\" && mv \"%s.tmp\" \"%s\"", state_receipt, state_receipt, state_receipt, state_receipt), "bind worker fixture receipt");
    }
    must(sh("jq -s '.' \"%s\" > \"%s\"", state_receipt, state_comments), "build worker comments");
    if (strcmp(name, "older-optional") == 0 || strcmp(name, "older-nightly") == 0)
    {
        must(sh("jq '. += [.[0] | .id=9000 | .body |= (gsub(\"\\\\t101\\\\t\";\"\\t100\\t\") + \"\\n<!-- buster-bench-worker\\t699 -->\\n\")]' \"%s\" > \"%s.tmp\" && mv \"%s.tmp\" \"%s\"", state_comments, state_comments, state_comments, state_comments), "add older receipt fixture");
        char older_receipt[4096];
        char old_payload[4096];
        format_text(older_receipt, sizeof(older_receipt), "%s/older-receipt.json", state);
        format_text(old_payload, sizeof(old_payload), "%s/old-payload", state);
        must(sh("jq '.[1]' \"%s\" > \"%s\"", state_comments, older_receipt), "extract older receipt");
        must(sh("cp -R \"%s/payload\" \"%s\"", state, old_payload), "copy old payload");
        char old_request[4096];
        char old_origin[4096];
        format_text(old_request, sizeof(old_request), "%s/request.tsv", old_payload);
        format_text(old_origin, sizeof(old_origin), "%s/origin.tsv", old_payload);
        must(replace_substring_in_file(old_request, "comment_id\t101", "comment_id\t100") ? 0 : 1, "update old comment id");
        char* digest = cap("sha256sum \"%s\" | cut -d' ' -f1", old_request);
        must(replace_substring_in_file(old_origin, "dispatcher_run\t700", "dispatcher_run\t6990") ? 0 : 1, "update old dispatcher run");
        must(replace_substring_in_file(old_origin, "receipt\t9001", "receipt\t9000") ? 0 : 1, "update old receipt id");
        char line[256];
        format_text(line, sizeof(line), "request_sha256\t%s", digest);
        char* origin_data = read_text(old_origin);
        if (origin_data == NULL)
        {
            free(digest);
            fail_fixture("missing old origin");
        }
        char* at = strstr(origin_data, "request_sha256\t");
        if (at != NULL)
        {
            char* end = strchr(at, '\n');
            size_t prefix = (size_t)(at - origin_data);
            size_t suffix = end != NULL ? strlen(end + 1) : 0;
            char* updated = malloc(prefix + strlen(line) + 1 + suffix + 1);
            if (updated == NULL)
            {
                free(origin_data);
                free(digest);
                fail_fixture("out of memory");
            }
            memcpy(updated, origin_data, prefix);
            memcpy(updated + prefix, line, strlen(line));
            updated[prefix + strlen(line)] = '\n';
            if (end != NULL)
            {
                memcpy(updated + prefix + strlen(line) + 1, end + 1, suffix + 1);
            }
            else
            {
                updated[prefix + strlen(line) + 1] = 0;
            }
            write_text(old_origin, updated);
            free(updated);
        }
        free(origin_data);
        free(digest);
        (void)sh("rm -f \"%s/old-request.zip\"", state);
        must(sh("cd \"%s\" && zip -q \"%s/old-request.zip\" request.tsv selection.txt files.txt origin.tsv", old_payload, state), "pack old request");
    }
    char out[4096];
    format_text(out, sizeof(out), "%s/out", state);
    prepare_worker_env(state, name, "workflow_run", fixtures_event, fixed_now, controller_sha, "701", outputs, summary, NULL);
    int status = invoke_worker_format(log_path, "%s \"%s\" 700 1", operation, out);
    if (file_contains(log_path, "unexpected offline API call:"))
    {
        show_file(log_path);
        fail_fixture("%s/%s: missing fixture endpoint", operation, name);
    }
    if (strcmp(operation, "claim") == 0)
    {
        if (status != 0)
        {
            show_file(log_path);
            fail_fixture("%s: claim failed", name);
        }
        char expected_line[128];
        format_text(expected_line, sizeof(expected_line), "admitted=%s", expected ? "true" : "false");
        char message[256];
        format_text(message, sizeof(message), "%s: incorrect worker claim", name);
        has(outputs, expected_line, message);
        char updated_path[4096];
        format_text(updated_path, sizeof(updated_path), "%s/updated.json", state);
        if (expected)
        {
            if (!exists(updated_path))
            {
                fail_fixture("successful claim did not bind the receipt");
            }
            if (sh("jq -e '.body | contains(\"<!-- buster-bench-worker\\t701 -->\")' \"%s\" > /dev/null", updated_path) != 0)
            {
                fail_fixture("receipt lacks exact worker binding");
            }
            checked();
        }
        else
        {
            if (exists(updated_path))
            {
                fail_fixture("denied worker overwrote another worker receipt");
            }
            checked();
        }
    }
    else
    {
        if (expected)
        {
            if (status != 0)
            {
                show_file(log_path);
                fail_fixture("%s: preflight failed", name);
            }
        }
        else if (status == 0)
        {
            fail_fixture("%s: preflight admitted unsafe worker", name);
        }
        checked();
        if (sh("grep -E '^(POST|PATCH|DELETE) ' \"%s\" > /dev/null 2>&1", calls) == 0)
        {
            fail_fixture("%s: native preflight used writer operations", name);
        }
        checked();
    }
    if (strcmp(name, "older-optional") == 0)
    {
        has(calls, "POST repos/buster14a/buster/actions/runs/699/cancel", "obsolete optional worker was not superseded");
    }
    else if (sh("grep -E '^POST .*actions/.*/cancel$' \"%s\" > /dev/null 2>&1", calls) == 0)
    {
        fail_fixture("%s: cancelled a nightly or unrelated run", name);
    }
    else
    {
        checked();
    }
}

static void run_worker_stages(void)
{
    worker_stage("complete", "claim", true);
    worker_stage("another-worker", "claim", false);
    worker_stage("older-optional", "claim", true);
    worker_stage("older-nightly", "claim", true);
    worker_stage("complete", "preflight", true);
    worker_stage("another-worker", "preflight", false);
    worker_stage("closed", "preflight", false);
    worker_stage("demoted-reviewer", "preflight", false);
    worker_stage("admit-changed-head", "preflight", false);
    char native_bin[4096];
    format_text(native_bin, sizeof(native_bin), "%s/native-bin", work);
    must(sh("mkdir -p \"%s\"", native_bin), "create native-bin");
    char* fixture_unzip = cap("command -v unzip");
    char* bsdtar_path = NULL;
    char* unzip_path = NULL;
    if (asprintf(&bsdtar_path, "%s/bsdtar", native_bin) < 0 || asprintf(&unzip_path, "%s/unzip", native_bin) < 0)
    {
        fail_fixture("out of memory");
    }
    write_text(bsdtar_path,
        "#!/usr/bin/env bash\n"
        "set -euo pipefail\n"
        "case \"$1\" in\n"
        "    -tf) exec \"$FIXTURE_UNZIP\" -Z1 \"$2\" ;;\n"
        "    -xOf) exec \"$FIXTURE_UNZIP\" -p \"$2\" \"$3\" ;;\n"
        "    *) exit 99 ;;\n"
        "esac\n");
    write_text(unzip_path,
        "#!/usr/bin/env bash\n"
        "printf 'direct unzip invocation on the native runner\\n' >&2\n"
        "exit 127\n");
    must(sh("chmod +x \"%s\" \"%s\"", bsdtar_path, unzip_path), "chmod native wrappers");
    char* old_path = strdup(getenv("PATH") != NULL ? getenv("PATH") : "/usr/bin:/bin");
    char new_path[8192];
    format_text(new_path, sizeof(new_path), "%s:%s", native_bin, old_path);
    export_env("PATH", new_path);
    export_env("FIXTURE_UNZIP", fixture_unzip);
    worker_stage("bsdtar-only", "preflight", true);
    export_env("PATH", old_path);
    (void)unsetenv("FIXTURE_UNZIP");
    free(old_path);
    free(fixture_unzip);
    free(bsdtar_path);
    free(unzip_path);
}

static const char timing_fixture[] =
    "time-runs: completed warmups: rounds=1 slots=1\n"
    "run 1 list 1: 9.000000 ms wall, 8.000 ms user, 0.000 ms system, 1 KiB wait4 peak, 0 minor faults, 0 major, 0 user cycles, 0 instructions, status 0\n"
    "run 2 list 1: 10.000000 ms wall, 8.000 ms user, 0.000 ms system, 1 KiB wait4 peak, 0 minor faults, 0 major, 0 user cycles, 0 instructions, status 0\n"
    "run 3 list 1: 11.000000 ms wall, 8.000 ms user, 0.000 ms system, 1 KiB wait4 peak, 0 minor faults, 0 major, 0 user cycles, 0 instructions, status 0\n"
    "time-runs: done, 0 failed processes\n";

static const char wavefront_timing_fixture[] =
    "== Benchmark-Wavefront-throughput\n"
    "wavefront-corpus sqlite3\n"
    "first label=main wall_ns=11000000 faults=1\n"
    "sample round=1 slot=0 label=main prev=main state=self wall_ns=10000000 faults=1 rss_kb=1\n"
    "sample round=1 slot=1 label=head prev=head state=self wall_ns=9000000 faults=1 rss_kb=1\n"
    "sample round=2 slot=0 label=main prev=main state=self wall_ns=12000000 faults=1 rss_kb=1\n"
    "sample round=2 slot=1 label=head prev=head state=self wall_ns=10000000 faults=1 rss_kb=1\n"
    "sample round=3 slot=0 label=main prev=main state=self wall_ns=11000000 faults=1 rss_kb=1\n"
    "sample round=3 slot=1 label=head prev=head state=self wall_ns=9500000 faults=1 rss_kb=1\n"
    "pair | rounds=3 after warm-up round 0 | 2 runs of each arm in a row | no SMT sibling online\n";


static const char record_jq_program[] =
    "\n"
    "        ($request | split(\"\\n\") | map(select(length > 0) | split(\"\\t\") | {key:.[0],value:.[1]}) | from_entries) as $r |\n"
    "        {version:1,key:$r.key,pr:($r.pr|tonumber),group:\"block-0\",head:$r.head,head_tree:$r.head_tree,base:$r.base,base_tree:$r.base_tree,\n"
    "         controller:$r.controller,control_tree:$tree,recipe:$r.recipe,selection:$r.selection,mode:$r.mode,\n"
    "         status:\"complete\",exit_status:0,metrics:[{group:\"import\",status:\"complete\",metric:\"complete recipe wall time\",unit:\"ms\",\n"
    "         direction:\"lower is better\",verdict:\"descriptive_only\",values:{head:{samples:3,median:10,min:9,max:11}},\n"
    "         timing_path:\"import/timing.txt\",timing_sha256:$timing_hash,timing_bytes:$timing_bytes,\n"
    "         limitations:[\"Includes recipe startup, validation, internal repetitions and external reference tools\",\n"
    "             \"One host and one build layout; repeated runs are not independent layouts\",\n"
    "             \"Host lock and process snapshots do not establish uncontaminated isolation; isolation remains unknown\",\n"
    "             \"The A/A difference is descriptive; this recipe has no calibrated stability threshold\",\n"
    "             \"Observed ranges are not confidence intervals; no calibrated regression budget is applied\"]}]}";

static void report_case(const char* name, const char* expected)
{
    char state[4096];
    char calls[4096];
    char outputs[4096];
    char summary[4096];
    char log_path[4096];
    format_text(state, sizeof(state), "%s/report-%s", work, name);
    format_text(calls, sizeof(calls), "%s/calls", state);
    format_text(outputs, sizeof(outputs), "%s/outputs", state);
    format_text(summary, sizeof(summary), "%s/summary", state);
    format_text(log_path, sizeof(log_path), "%s/log", state);
    must(sh("mkdir -p \"%s/result/import\"", state), "create report state");
    write_text(calls, "");
    write_text(outputs, "");
    write_text(summary, "");
    export_env("STATE", state);
    char fixtures_comment[4096];
    char fixtures_event[4096];
    format_text(fixtures_comment, sizeof(fixtures_comment), "%s/comment.json", fixtures_dir);
    format_text(fixtures_event, sizeof(fixtures_event), "%s/event.json", fixtures_dir);
    char state_comment[4096];
    char state_receipt[4096];
    char state_comments[4096];
    format_text(state_comment, sizeof(state_comment), "%s/comment.json", state);
    format_text(state_receipt, sizeof(state_receipt), "%s/receipt.json", state);
    format_text(state_comments, sizeof(state_comments), "%s/comments.json", state);
    must(copy_file(fixtures_comment, state_comment) ? 0 : 1, "copy report comment");
    char complete_receipt[4096];
    format_text(complete_receipt, sizeof(complete_receipt), "%s/request-complete/receipt.json", work);
    must(sh("jq '.body += \"\\n<!-- buster-bench-worker\\t701 -->\\n\"' \"%s\" > \"%s\"", complete_receipt, state_receipt), "build report receipt");
    must(sh("jq -s '.' \"%s\" > \"%s\"", state_receipt, state_comments), "build report comments");
    must(sh("cp -R \"%s/request-complete/out/request\" \"%s/payload\"", work, state), "copy report payload");
    pack_request(state);
    char worker_path[4096];
    char timing_path[4096];
    char record_path[4096];
    char record_temp[4096];
    format_text(worker_path, sizeof(worker_path), "%s/worker.json", state);
    format_text(timing_path, sizeof(timing_path), "%s/result/import/timing.txt", state);
    format_text(record_path, sizeof(record_path), "%s/result/record.json", state);
    format_text(record_temp, sizeof(record_temp), "%s/result/record.tmp", state);
    must(sh("jq -n --arg sha \"$CONTROLLER\" '{id:701,run_attempt:1,workflow_id:1701,path:\".github/workflows/bench-run.yml\",event:\"workflow_run\",\n"
        "    head_branch:\"main\",head_sha:$sha,head_repository:{id:1421805693},repository:{id:1421805693},status:\"completed\",conclusion:\"success\",display_title:\"Bench request 700\"}' > \"%s\"", worker_path), "write worker fixture");
    write_text(timing_path, strncmp(name, "wavefront", 9) == 0 ? wavefront_timing_fixture : timing_fixture);
    char command[16384];
    format_text(command, sizeof(command),
        "jq -n --rawfile request \"%s/payload/request.tsv\" --arg tree \"%s\" "
        "--arg timing_hash \"$(sha256sum \"%s\" | cut -d' ' -f1)\" "
        "--argjson timing_bytes \"$(stat -c %%s \"%s\")\" "
        "'%s' > \"%s\"",
        state, base_tree_sha, timing_path, timing_path, record_jq_program, record_path);
    must(sh("%s", command), "write record fixture");
    if (strncmp(name, "wavefront", 9) == 0)
    {
        char bench_run[4096];
        char wavefront_metric[4096];
        format_text(bench_run, sizeof(bench_run), "%s/bench-run-fixture", work);
        format_text(wavefront_metric, sizeof(wavefront_metric), "%s/wavefront-metric.json", state);
        if (!exists(bench_run))
        {
            must(sh("clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing '%s/src/buster/tools/ci/bench-run.c' -o '%s'", root, bench_run), "compile bench-run fixture");
        }
        must(sh("'%s' report --mode named --timing '%s' > '%s' && jq --slurpfile metric '%s' --arg sha \"$(sha256sum \"%s\" | cut -d' ' -f1)\" --argjson bytes \"$(stat -c %%s \"%s\")\" '.metrics = [($metric[0] + {group:\"import\", timing_path:\"import/timing.txt\", timing_sha256:$sha, timing_bytes:$bytes})]' '%s' > '%s.tmp' && mv '%s.tmp' '%s'", bench_run, timing_path, wavefront_metric, wavefront_metric, timing_path, timing_path, record_path, record_path, record_path, record_path), "write wavefront record fixture");
    }
    if (strcmp(name, "wavefront-fixed-flags") == 0)
    {
        must(sh("jq '.wavefront_flags={head:\"tree\",base:\"fixed copy\"}' \"%s\" > \"%s\"", record_path, record_temp), "mutate wavefront-fixed-flags");
    }
    else if (strcmp(name, "wavefront-own-flags") == 0)
    {
        must(sh("jq '.wavefront_flags={head:\"tree\",base:\"tree\"}' \"%s\" > \"%s\"", record_path, record_temp), "mutate wavefront-own-flags");
    }
    else if (strcmp(name, "wavefront-unknown-flags") == 0)
    {
        must(sh("jq '.wavefront_flags={head:\"tree\",base:\"<b>unsafe</b>\"}' \"%s\" > \"%s\"", record_path, record_temp), "mutate wavefront-unknown-flags");
    }
    else if (strcmp(name, "hosted-runtime") == 0)
    {
        must(sh("jq '.bundle_runtime_sha256=(\"d\" * 64)' \"%s\" > \"%s\"", record_path, record_temp), "mutate hosted-runtime");
    }
    else if (strcmp(name, "invalid-runtime") == 0)
    {
        must(sh("jq '.bundle_runtime_sha256=false' \"%s\" > \"%s\"", record_path, record_temp), "mutate invalid-runtime");
    }
    else if (strcmp(name, "wrong-head") == 0)
    {
        must(sh("jq --arg head \"$BASE\" '.head=$head' \"%s\" > \"%s\"", record_path, record_temp), "mutate wrong-head");
    }
    else if (strcmp(name, "wrong-tree") == 0)
    {
        must(sh("jq '.control_tree=\"ffffffffffffffffffffffffffffffffffffffff\"' \"%s\" > \"%s\"", record_path, record_temp), "mutate wrong-tree");
    }
    else if (strcmp(name, "malformed-metric") == 0)
    {
        must(sh("jq '.metrics[0].values.head.median=\"<script>unsafe</script>\"' \"%s\" > \"%s\"", record_path, record_temp), "mutate malformed-metric");
    }
    else if (strcmp(name, "false-median") == 0)
    {
        must(sh("jq '.metrics[0].values.head.median=10.5' \"%s\" > \"%s\"", record_path, record_temp), "mutate false-median");
    }
    else if (strcmp(name, "duplicate-metric") == 0)
    {
        must(sh("jq '.metrics += [.metrics[0]]' \"%s\" > \"%s\"", record_path, record_temp), "mutate duplicate-metric");
    }
    else if (strcmp(name, "failed-build") == 0)
    {
        must(sh("jq '.status=\"invalid_incomplete\" | .exit_status=1 | .metrics=[]' \"%s\" > \"%s\"", record_path, record_temp), "mutate failed-build");
    }
    else if (strcmp(name, "missing-timing") == 0)
    {
        must(sh("rm \"%s\"", timing_path), "remove timing fixture");
    }
    else if (strcmp(name, "changed-timing") == 0)
    {
        append_text(timing_path, "run 4 list 1: 1 ms wall, status 0\n");
    }
    else if (strcmp(name, "worker-failure") == 0)
    {
        must(sh("jq '.conclusion=\"failure\"' \"%s\" > \"%s.tmp\" && mv \"%s.tmp\" \"%s\"", worker_path, worker_path, worker_path, worker_path), "mutate worker-failure");
    }
    else if (strcmp(name, "duplicate-worker") == 0)
    {
        must(sh("jq '.body |= sub(\"worker\\\\t701\";\"worker\\t702\")' \"%s\" > \"%s.tmp\" && mv \"%s.tmp\" \"%s\"", state_receipt, state_receipt, state_receipt, state_receipt), "mutate duplicate-worker");
    }
    else if (strcmp(name, "no-request") == 0)
    {
        must(sh("jq '.conclusion=\"skipped\" | .display_title += \" no-request-v1\"' \"%s\" > \"%s.tmp\" && mv \"%s.tmp\" \"%s\"", worker_path, worker_path, worker_path, worker_path), "mutate no-request");
    }
    else if (strcmp(name, "marked-worker") == 0)
    {
        must(sh("jq '.display_title += \" no-request-v1\"' \"%s\" > \"%s.tmp\" && mv \"%s.tmp\" \"%s\"", worker_path, worker_path, worker_path, worker_path), "mutate marked-worker");
    }
    else if (strcmp(name, "rerun-command") == 0)
    {
        // The accepted command ran again before its worker claimed it: the new worker skips, and its reader still ends the request.
        must(sh("jq '.conclusion=\"skipped\"' \"%s\" > \"%s.tmp\" && mv \"%s.tmp\" \"%s\"", worker_path, worker_path, worker_path, worker_path), "mutate rerun-command");
        must(sh("jq '.body |= sub(\"\\n<!-- buster-bench-worker\\t701 -->\\n\";\"\")' \"%s\" > \"%s.tmp\" && mv \"%s.tmp\" \"%s\"", state_receipt, state_receipt, state_receipt, state_receipt), "unbind rerun-command");
        must(sh("jq -s '.' \"%s\" > \"%s\"", state_receipt, state_comments), "list rerun-command's receipt");
    }
    if (exists(record_temp))
    {
        must(sh("mv \"%s\" \"%s\"", record_temp, record_path), "replace record fixture");
    }
    char result_report[4096];
    format_text(result_report, sizeof(result_report), "%s/result/report.md", state);
    write_text(result_report, "NEVER RENDER THIS UNTRUSTED MARKDOWN\n");
    must(sh("cd \"%s/result\" && zip -qr \"%s/result.zip\" .", state, state), "pack result archive");
    char* result_key = cap("awk -F '\\t' '$1 == \"key\" {print $2}' \"%s/payload/request.tsv\"", state);
    export_env("RESULT_KEY", result_key);
    free(result_key);
    char result_artifacts[4096];
    format_text(result_artifacts, sizeof(result_artifacts), "%s/result-artifacts.json", state);
    must(sh("jq -n --arg name \"bench-result-$RESULT_KEY-block-0-1\" --argjson size \"$(stat -c %%s \"%s/result.zip\")\" '{total_count:1,artifacts:[{id:8101,name:$name,expired:false,size_in_bytes:$size,workflow_run:{id:701}}]}' > \"%s\"", state, result_artifacts), "write result artifacts");
    char out[4096];
    format_text(out, sizeof(out), "%s/out", state);
    prepare_worker_env(state, name, "workflow_run", fixtures_event, fixed_now, controller_sha, "702", outputs, summary, NULL);
    int status = invoke_worker_format(log_path, "report \"%s\" 701 1", out);
    if (status != 0)
    {
        show_file(log_path);
        fail_fixture("%s: report failed with %d", name, status);
    }
    checked();
    char updated_path[4096];
    format_text(updated_path, sizeof(updated_path), "%s/updated.json", state);
    if (strcmp(expected, "untouched") == 0)
    {
        if (exists(updated_path))
        {
            fail_fixture("duplicate worker overwrote the actual worker result");
        }
        checked();
    }
    else
    {
        if (!nonempty(updated_path))
        {
            show_file(log_path);
            fail_fixture("%s: no result comment", name);
        }
        char outcome_command[8192];
        format_text(outcome_command, sizeof(outcome_command), "jq -e --arg outcome 'Outcome: **%s**' '.body | contains($outcome)' \"%s\" > /dev/null", expected, updated_path);
        if (sh("%s", outcome_command) != 0)
        {
            show_file(log_path);
            show_file(updated_path);
            fail_fixture("%s: wrong outcome", name);
        }
        checked();
        if (sh("jq -e '.body | contains(\"NEVER RENDER THIS UNTRUSTED MARKDOWN\") | not' \"%s\" > /dev/null", updated_path) != 0)
        {
            fail_fixture("raw candidate Markdown reached a privileged comment");
        }
        checked();
        // The row, and only that of a side with the fixed copy, says so (#5964).
        const bool copied = strcmp(name, "wavefront-fixed-flags") == 0;
        if (sh("jq -e '.body | contains(\" ms; base built with the fixed copy of the drivers'\"'\"' flags, perhaps not its own: approximate, doesn'\"'\"'t qualify a flag change |\") == %s and (contains(\"fixed copy\") == %s)' \"%s\" > /dev/null",
            copied ? "true" : "false", copied ? "true" : "false", updated_path) != 0)
        {
            show_file(updated_path);
            fail_fixture("%s: wrong note on the drivers' flags", name);
        }
        checked();
        if (strcmp(name, "closed") == 0 || strcmp(name, "edited") == 0 || strcmp(name, "deleted") == 0)
        {
            if (sh("jq -e '.body | contains(\"**Stale:**\")' \"%s\" > /dev/null", updated_path) != 0)
            {
                fail_fixture("%s: historical result lacks stale warning", name);
            }
            checked();
        }
        if (strcmp(name, "hosted-runtime") == 0)
        {
            if (sh("jq -e '.body | contains(\"Verified installed runtime SHA-256 `\" + (\"d\" * 64) + \"`.\")' \"%s\" > /dev/null", updated_path) != 0)
            {
                fail_fixture("report omitted the installed bundle identity");
            }
            checked();
        }
    }
    if (sh("grep -E '^(POST|DELETE) ' \"%s\" > /dev/null 2>&1", calls) == 0)
    {
        fail_fixture("%s: report created a new comment or allocated work", name);
    }
    checked();
}

static void run_report_cases(void)
{
    report_case("complete", "completed");
    report_case("hosted-runtime", "completed");
    report_case("wavefront", "completed");
    report_case("wavefront-own-flags", "completed");
    report_case("wavefront-fixed-flags", "completed");
    report_case("wavefront-unknown-flags", "failed");
    const char* failed_names[] = {
        "absent-evidence", "invalid-runtime", "wrong-head", "wrong-tree", "malformed-metric", "false-median",
        "duplicate-metric", "failed-build", "missing-timing", "changed-timing", "worker-failure"
    };
    for (size_t i = 0; i < sizeof(failed_names) / sizeof(failed_names[0]); i += 1)
    {
        report_case(failed_names[i], "failed");
    }
    report_case("duplicate-worker", "untouched");
    report_case("no-request", "untouched");
    report_case("marked-worker", "completed");
    report_case("rerun-command", "failed");
    const char* completed_names[] = { "closed", "edited", "deleted" };
    for (size_t i = 0; i < 3; i += 1)
    {
        report_case(completed_names[i], "completed");
    }
}

static char* shell_quote_text(const char* value)
{
    size_t length = strlen(value);
    char* quoted = malloc(length * 4 + 3);
    if (quoted != NULL)
    {
        size_t at = 0;
        quoted[at++] = '\'';
        for (size_t i = 0; i < length; i += 1)
        {
            if (value[i] == '\'')
            {
                memcpy(quoted + at, "'\\''", 4);
                at += 4;
            }
            else
            {
                quoted[at++] = value[i];
            }
        }
        quoted[at++] = '\'';
        quoted[at] = 0;
    }
    return quoted;
}

static void buffer_append(char** buffer, size_t* length, size_t* capacity, const char* data, size_t size)
{
    if (*length + size + 1 > *capacity)
    {
        size_t next = *capacity == 0 ? 4096 : *capacity;
        while (next < *length + size + 1)
        {
            next *= 2;
        }
        char* grown = realloc(*buffer, next);
        if (grown == NULL)
        {
            fail_fixture("out of memory");
        }
        *buffer = grown;
        *capacity = next;
    }
    memcpy(*buffer + *length, data, size);
    *length += size;
    (*buffer)[*length] = 0;
}

static char* workflow_section(const char* path, const char* header, bool triggers)
{
    char* data = read_text(path);
    char* result = NULL;
    size_t result_length = 0;
    size_t result_capacity = 0;
    if (data != NULL)
    {
        const char* line = data;
        bool copying = false;
        while (*line != 0)
        {
            const char* newline = strchr(line, '\n');
            size_t raw_length = newline != NULL ? (size_t)(newline - line) + 1 : strlen(line);
            size_t content_length = newline != NULL ? raw_length - 1 : raw_length;
            if (!copying)
            {
                if (content_length == strlen(header) && memcmp(line, header, content_length) == 0)
                {
                    copying = true;
                }
            }
            else
            {
                bool stop = false;
                if (triggers)
                {
                    if (content_length > 0 && line[0] != ' ' && line[0] != '\t' && line[0] != '#')
                    {
                        stop = true;
                    }
                }
                else if (content_length >= 3 && line[0] == ' ' && line[1] == ' ' && line[2] != ' ')
                {
                    stop = true;
                }
                if (stop)
                {
                    break;
                }
                buffer_append(&result, &result_length, &result_capacity, line, raw_length);
            }
            if (newline == NULL)
            {
                break;
            }
            line = newline + 1;
        }
        free(data);
    }
    if (result == NULL)
    {
        result = strdup("");
    }
    return result;
}

static const char* line_skip(const char* at)
{
    const char* newline = strchr(at, '\n');
    return newline != NULL ? newline + 1 : at + strlen(at);
}

static bool has_forbidden_write(const char* text)
{
    bool found = false;
    for (size_t i = 0; !found && text[i] != 0; i += 1)
    {
        if (text[i] == ':')
        {
            size_t j = i + 1;
            while (text[j] == ' ' || text[j] == '\t')
            {
                j += 1;
            }
            if (strncmp(text + j, "write", 5) == 0)
            {
                char next = text[j + 5];
                found = next == 0 || next == ' ' || next == '\t' || next == '\n' || next == '\r';
            }
        }
    }
    return found;
}

static bool triggers_forbid(const char* triggers)
{
    const char* at = triggers;
    bool forbidden = false;
    while (*at != 0 && !forbidden)
    {
        const char* prefixes[] = { "  pull_request:", "  pull_request_target:", "  merge_group:", "  push:", "  schedule:" };
        for (size_t i = 0; i < 5 && !forbidden; i += 1)
        {
            size_t length = strlen(prefixes[i]);
            if (strncmp(at, prefixes[i], length) == 0 && (at[length] == ' ' || at[length] == '\n' || at[length] == '\r' || at[length] == 0))
            {
                forbidden = true;
            }
        }
        at = line_skip(at);
    }
    return forbidden;
}

// The repository's own workflows, whose failure is explained; a mutant's is expected.
static char checked_workflows[4096];

// The part of GitHub's expressions that the three workflows' conditions and run title use, evaluated from the
// workflows' own text: ||, &&, !, ==, !=, parentheses, literals, contexts, startsWith and endsWith. Anything else fails.
typedef enum ExpressionKind
{
    EXPRESSION_NULL,
    EXPRESSION_BOOL,
    EXPRESSION_NUMBER,
    EXPRESSION_STRING,
} ExpressionKind;

typedef struct ExpressionValue ExpressionValue;
struct ExpressionValue
{
    ExpressionKind kind;
    double number;
    char text[256];
};

typedef struct ExpressionContext ExpressionContext;
struct ExpressionContext
{
    const char* name;
    ExpressionKind kind;
    const char* text;
};

typedef struct Expression Expression;
struct Expression
{
    const char* at;
    const ExpressionContext* contexts;
    size_t context_count;
};

static ExpressionValue expression_or(Expression* expression);

static ExpressionValue expression_make(ExpressionKind kind, const char* text)
{
    ExpressionValue value = { .kind = kind };
    format_text(value.text, sizeof(value.text), "%s", kind == EXPRESSION_STRING ? text : "");
    value.number = kind == EXPRESSION_NUMBER || kind == EXPRESSION_BOOL ? strtod(text, NULL) : 0;
    return value;
}

static ExpressionValue expression_bool(bool truth)
{
    return expression_make(EXPRESSION_BOOL, truth ? "1" : "0");
}

static bool expression_truth(const ExpressionValue* value)
{
    return value->kind == EXPRESSION_STRING ? value->text[0] != 0 : value->number != 0;
}

static bool expression_take(Expression* expression, const char* token)
{
    while (*expression->at == ' ' || *expression->at == '\n')
    {
        expression->at += 1;
    }
    const size_t length = strlen(token);
    const bool taken = strncmp(expression->at, token, length) == 0;
    expression->at += taken ? length : 0;
    return taken;
}

static void expression_need(Expression* expression, const char* token)
{
    if (!expression_take(expression, token))
    {
        fail_fixture("workflow expression: expected %s at %.40s", token, expression->at);
    }
}

static ExpressionValue expression_primary(Expression* expression)
{
    ExpressionValue value = { 0 };
    if (expression_take(expression, "!"))
    {
        ExpressionValue inner = expression_primary(expression);
        value = expression_bool(!expression_truth(&inner));
    }
    else if (expression_take(expression, "("))
    {
        value = expression_or(expression);
        expression_need(expression, ")");
    }
    else if (expression_take(expression, "'"))
    {
        const char* end = strchr(expression->at, '\'');
        if (end == NULL || end[1] == '\'')
        {
            fail_fixture("workflow expression: unsupported string");
        }
        char text[256];
        format_text(text, sizeof(text), "%.*s", (int)(end - expression->at), expression->at);
        value = expression_make(EXPRESSION_STRING, text);
        expression->at = end + 1;
    }
    else
    {
        char name[256];
        const size_t length = strspn(expression->at, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.");
        format_text(name, sizeof(name), "%.*s", (int)length, expression->at);
        expression->at += length;
        const bool starts = strcmp(name, "startsWith") == 0;
        bool found = false;
        if (starts || strcmp(name, "endsWith") == 0)
        {
            expression_need(expression, "(");
            ExpressionValue whole = expression_or(expression);
            expression_need(expression, ",");
            ExpressionValue part = expression_or(expression);
            expression_need(expression, ")");
            const size_t whole_length = strlen(whole.text);
            const size_t part_length = strlen(part.text);
            const bool fits = part_length <= whole_length;
            value = expression_bool(fits && strncasecmp(whole.text + (starts || !fits ? 0 : whole_length - part_length), part.text, part_length) == 0);
            found = true;
        }
        else if (strcmp(name, "true") == 0 || strcmp(name, "false") == 0)
        {
            value = expression_bool(name[0] == 't');
            found = true;
        }
        else if (name[0] >= '0' && name[0] <= '9')
        {
            value = expression_make(EXPRESSION_NUMBER, name);
            found = true;
        }
        for (size_t i = 0; !found && i < expression->context_count; i += 1)
        {
            if (strcmp(expression->contexts[i].name, name) == 0)
            {
                value = expression_make(expression->contexts[i].kind, expression->contexts[i].text);
                found = true;
            }
        }
        if (!found)
        {
            fail_fixture("workflow expression: unknown name %s", name);
        }
    }
    return value;
}

static ExpressionValue expression_equality(Expression* expression)
{
    ExpressionValue left = expression_primary(expression);
    const bool equal = expression_take(expression, "==");
    if (equal || expression_take(expression, "!="))
    {
        ExpressionValue right = expression_primary(expression);
        const bool same = left.kind == right.kind && left.number == right.number && strcasecmp(left.text, right.text) == 0;
        left = expression_bool(same == equal);
    }
    return left;
}

static ExpressionValue expression_and(Expression* expression)
{
    ExpressionValue left = expression_equality(expression);
    while (expression_take(expression, "&&"))
    {
        ExpressionValue right = expression_equality(expression);
        left = expression_truth(&left) ? right : left;
    }
    return left;
}

static ExpressionValue expression_or(Expression* expression)
{
    ExpressionValue left = expression_and(expression);
    while (expression_take(expression, "||"))
    {
        ExpressionValue right = expression_and(expression);
        left = expression_truth(&left) ? left : right;
    }
    return left;
}

static ExpressionValue expression_whole(const char* text, const ExpressionContext* contexts, size_t context_count)
{
    Expression expression = { .at = text, .contexts = contexts, .context_count = context_count };
    ExpressionValue value = expression_or(&expression);
    (void)expression_take(&expression, "");
    if (*expression.at != 0)
    {
        fail_fixture("workflow expression: left over: %.40s", expression.at);
    }
    return value;
}

// The one job's `if: >-` block: the more deeply indented lines below it.
static char* workflow_condition(const char* path, const char* job)
{
    char* section = workflow_section(path, job, false);
    const char* at = strstr(section, "    if: >-\n");
    if (at == NULL)
    {
        fail_fixture("%s:%s has no condition", path, job);
    }
    at = line_skip(at);
    char* condition = NULL;
    size_t length = 0;
    size_t capacity = 0;
    while (strncmp(at, "      ", 6) == 0)
    {
        const char* next = line_skip(at);
        buffer_append(&condition, &length, &capacity, at, (size_t)(next - at));
        at = next;
    }
    free(section);
    return condition;
}

// bench-run.yml's run title, its ${{ }} parts evaluated.
static void workflow_title(const char* path, const ExpressionContext* contexts, size_t context_count, char* title, size_t capacity)
{
    char* data = read_text(path);
    char* at = data != NULL ? strstr(data, "\nrun-name: ") : NULL;
    if (at == NULL)
    {
        fail_fixture("%s has no run title", path);
    }
    at += strlen("\nrun-name: ");
    at[strcspn(at, "\n")] = 0;
    title[0] = 0;
    while (*at != 0)
    {
        char* open = strstr(at, "${{");
        char* close = open != NULL ? strstr(open, "}}") : NULL;
        const size_t used = strlen(title);
        if (close == NULL)
        {
            format_text(title + used, capacity - used, "%s", at);
            at += strlen(at);
        }
        else
        {
            *open = 0;
            *close = 0;
            ExpressionValue value = expression_whole(open + 3, contexts, context_count);
            char number[32];
            format_text(number, sizeof(number), "%.0f", value.number);
            format_text(title + used, capacity - used, "%s%s", at, value.kind == EXPRESSION_NUMBER ? number : value.text);
            at = close + 2;
        }
    }
    free(data);
}

typedef struct ReportChain ReportChain;
struct ReportChain
{
    const char* name;
    // The command's run as the worker sees it, and what then happened to the worker: NULL is what its condition gives.
    const char* command_conclusion;
    const char* command_attempt;
    const char* worker_conclusion;
    const char* worker_attempt;
    // NULL is the title that the worker's own definition gives.
    const char* worker_title;
    bool worker_runs;
    bool reader_runs;
};

// Whether each chain of runs gets its worker and its reader. Only a command that never ran gets no reader.
static bool report_chains(const char* directory, const char** wrong)
{
    static const ReportChain chains[] = {
        { "an ordinary comment", "skipped", "1", NULL, "1", NULL, false, false },
        { "a comment on an issue", "skipped", "1", NULL, "1", NULL, false, false },
        { "an ordinary comment run again", "skipped", "2", NULL, "1", NULL, false, true },
        { "a bad command", "success", "1", "success", "1", NULL, true, true },
        { "a failed command", "failure", "1", NULL, "1", NULL, false, true },
        { "a cancelled command", "cancelled", "1", NULL, "1", NULL, false, true },
        { "an accepted command", "success", "1", "success", "1", NULL, true, true },
        { "an accepted command whose worker failed", "success", "1", "failure", "1", NULL, true, true },
        { "an accepted command whose worker was cancelled", "success", "1", "cancelled", "1", NULL, true, true },
        { "an accepted command whose worker timed out", "success", "1", "timed_out", "1", NULL, true, true },
        { "an accepted command run again", "success", "2", NULL, "1", NULL, false, true },
        { "an accepted command that skipped when run again", "skipped", "2", NULL, "1", NULL, false, true },
        { "a skipped worker run again", "skipped", "1", NULL, "2", NULL, false, true },
        { "a skipped worker from before the marker", "skipped", "1", NULL, "1", "Bench request 700", false, true },
        { "a skipped worker with a later marker", "skipped", "1", NULL, "1", "Bench request 700 no-request-v2", false, true },
        { "a skipped worker without a title", "skipped", "1", NULL, "1", "", false, true },
        { "a marked worker that was cancelled", "skipped", "1", "cancelled", "1", NULL, false, true },
    };
    char run_file[4096];
    char report_file[4096];
    format_text(run_file, sizeof(run_file), "%s/bench-run.yml", directory);
    format_text(report_file, sizeof(report_file), "%s/bench-report.yml", directory);
    char* worker_condition = workflow_condition(run_file, "  resolve:");
    char* reader_condition = workflow_condition(report_file, "  report:");
    *wrong = NULL;
    for (size_t i = 0; i < sizeof(chains) / sizeof(chains[0]) && *wrong == NULL; i += 1)
    {
        const ReportChain* chain = &chains[i];
        const ExpressionContext command[] = {
            { "github.repository_id", EXPRESSION_STRING, "1421805693" },
            { "github.event_name", EXPRESSION_STRING, "workflow_run" },
            { "github.event.workflow_run.id", EXPRESSION_NUMBER, "700" },
            { "github.event.workflow_run.event", EXPRESSION_STRING, "issue_comment" },
            { "github.event.workflow_run.path", EXPRESSION_STRING, ".github/workflows/bench-request.yml" },
            { "github.event.workflow_run.head_branch", EXPRESSION_STRING, "main" },
            { "github.event.workflow_run.head_repository.id", EXPRESSION_NUMBER, "1421805693" },
            { "github.event.workflow_run.conclusion", EXPRESSION_STRING, chain->command_conclusion },
            { "github.event.workflow_run.run_attempt", EXPRESSION_NUMBER, chain->command_attempt },
        };
        const size_t command_count = sizeof(command) / sizeof(command[0]);
        ExpressionValue worker = expression_whole(worker_condition, command, command_count);
        const bool worker_runs = expression_truth(&worker);
        char title[512];
        workflow_title(run_file, command, command_count, title, sizeof(title));
        const char* conclusion = chain->worker_conclusion != NULL ? chain->worker_conclusion : "skipped";
        const ExpressionContext result[] = {
            { "github.repository_id", EXPRESSION_STRING, "1421805693" },
            { "github.event_name", EXPRESSION_STRING, "workflow_run" },
            { "github.event.workflow_run.id", EXPRESSION_NUMBER, "701" },
            { "github.event.workflow_run.event", EXPRESSION_STRING, "workflow_run" },
            { "github.event.workflow_run.path", EXPRESSION_STRING, ".github/workflows/bench-run.yml" },
            { "github.event.workflow_run.head_branch", EXPRESSION_STRING, "main" },
            { "github.event.workflow_run.head_repository.id", EXPRESSION_NUMBER, "1421805693" },
            { "github.event.workflow_run.conclusion", EXPRESSION_STRING, conclusion },
            { "github.event.workflow_run.run_attempt", EXPRESSION_NUMBER, chain->worker_attempt },
            { "github.event.workflow_run.display_title", EXPRESSION_STRING, chain->worker_title != NULL ? chain->worker_title : title },
        };
        ExpressionValue reader = expression_whole(reader_condition, result, sizeof(result) / sizeof(result[0]));
        const bool plain_title = strcmp(title, "Bench request 700") == 0 || strcmp(title, "Bench request 700 no-request-v1") == 0;
        *wrong = worker_runs == chain->worker_runs && expression_truth(&reader) == chain->reader_runs && plain_title ? NULL : chain->name;
    }
    free(worker_condition);
    free(reader_condition);
    return *wrong == NULL;
}

static bool workflow_policy(const char* directory)
{
    char run_file[4096];
    char request_file[4096];
    char report_file[4096];
    format_text(run_file, sizeof(run_file), "%s/bench-run.yml", directory);
    format_text(request_file, sizeof(request_file), "%s/bench-request.yml", directory);
    format_text(report_file, sizeof(report_file), "%s/bench-report.yml", directory);
    char* native = workflow_section(run_file, "  native:", false);
    char* install = workflow_section(run_file, "  install-zen5:", false);
    char* prepare = workflow_section(run_file, "  prepare-zen5:", false);
    char* probe = workflow_section(request_file, "  probe:", false);
    char* request = workflow_section(request_file, "  request:", false);
    char* report = workflow_section(report_file, "  report:", false);
    bool ok = native != NULL && native[0] != 0 && probe != NULL && probe[0] != 0 &&
              request != NULL && request[0] != 0 && report != NULL && report[0] != 0;
    if (ok)
    {
        ok = strstr(native, "needs.claim.outputs.admitted == 'true'") != NULL &&
             strstr(native, "needs: [resolve, claim, install-zen5]") != NULL &&
             strstr(native, "(needs.resolve.outputs.bundle != 'true' || needs.install-zen5.result == 'success')") != NULL &&
             strstr(prepare, "if: needs.claim.outputs.admitted == 'true' && needs.resolve.outputs.bundle == 'true'") != NULL &&
             strstr(prepare, "uses: ./.github/workflows/prepare-zen5-bundle.yml") != NULL &&
             strstr(install, "if: needs.prepare-zen5.result == 'success'") != NULL &&
             strstr(install, "ref: ${{ needs.resolve.outputs.controller }}") != NULL &&
             strstr(install, "persist-credentials: false") != NULL &&
             strstr(install, "src/buster/tools/ci/bench-request-worker.c") != NULL &&
             strstr(install, "\"$RUNNER_TEMP/bench-request\" preflight ") != NULL;
    }
    if (ok)
    {
        ok = strstr(native, "group: buster-9700x-service-dispatch") != NULL &&
             strstr(native, "max-parallel: 1") != NULL &&
             strstr(native, "ref: ${{ needs.resolve.outputs.controller }}") != NULL &&
             strstr(native, "persist-credentials: false") != NULL &&
             strstr(native, "src/buster/tools/ci/bench-request-worker.c") != NULL &&
             strstr(native, "\"$RUNNER_TEMP/bench-request\" preflight ") != NULL;
    }
    if (ok)
    {
        ok = !has_forbidden_write(native) && !has_forbidden_write(install) && !has_forbidden_write(prepare) &&
             strstr(native, "secrets.") == NULL && strstr(install, "secrets.") == NULL && strstr(prepare, "secrets.") == NULL &&
             strstr(native, "persist-credentials: true") == NULL && strstr(install, "persist-credentials: true") == NULL && strstr(prepare, "persist-credentials: true") == NULL;
    }
    if (ok)
    {
        ok = strstr(probe, "concurrency:") == NULL &&
             strstr(probe, "revision_pin: ${{ steps.probe.outputs.revision_pin }}") != NULL &&
             strstr(request, "needs: probe") != NULL &&
             strstr(request, "if: needs.probe.outputs.eligible == 'true'") != NULL &&
             strstr(request, "BENCH_PROBE_PIN: ${{ needs.probe.outputs.revision_pin }}") != NULL &&
             strstr(request, "buster-fast-9700x-admission-pr-") != NULL &&
             strstr(report, "runs-on: ubuntu-26.04") != NULL &&
             strstr(report, "self-hosted") == NULL;
    }
    if (ok)
    {
        const char* wrong = NULL;
        ok = report_chains(directory, &wrong);
        if (!ok && strcmp(directory, checked_workflows) == 0)
        {
            fprintf(stderr, "wrong worker or reader for %s\n", wrong);
        }
    }
    if (ok)
    {
        char* run_triggers = workflow_section(run_file, "on:", true);
        char* request_triggers = workflow_section(request_file, "on:", true);
        ok = strstr(run_triggers, "workflow_run:") != NULL && !triggers_forbid(run_triggers) &&
             strstr(request_triggers, "issue_comment:") != NULL && strstr(request_triggers, "workflow_run:") == NULL;
        free(run_triggers);
        free(request_triggers);
    }
    free(native);
    free(install);
    free(prepare);
    free(probe);
    free(request);
    free(report);
    return ok;
}

static void workflow_mutant(const char* name, const char* file, const char* expression)
{
    char mutant[4096];
    format_text(mutant, sizeof(mutant), "%s/mutant-%s", work, name);
    must(sh("mkdir -p \"%s\" && cp \"%s\"/.github/workflows/bench-*.yml \"%s/\"", mutant, root, mutant), "copy mutant workflows");
    char* quoted = shell_quote_text(expression);
    must(sh("sed -i %s \"%s/%s\"", quoted, mutant, file), name);
    free(quoted);
    char root_file[4096];
    char mutant_file[4096];
    format_text(root_file, sizeof(root_file), "%s/.github/workflows/%s", root, file);
    format_text(mutant_file, sizeof(mutant_file), "%s/%s", mutant, file);
    if (sh("cmp -s \"%s\" \"%s\"", root_file, mutant_file) == 0)
    {
        fail_fixture("%s: mutation did not change workflow", name);
    }
    if (workflow_policy(mutant))
    {
        fail_fixture("%s: unsafe workflow mutant was accepted", name);
    }
    checked();
}

static void run_workflow_checks(void)
{
    char workflows[4096];
    format_text(workflows, sizeof(workflows), "%s/.github/workflows", root);
    format_text(checked_workflows, sizeof(checked_workflows), "%s", workflows);
    if (!workflow_policy(workflows))
    {
        fail_fixture("optional workflow privilege boundary changed");
    }
    checked();
    workflow_mutant("native-writer", "bench-run.yml", "/^  native:/,$s/pull-requests: read/pull-requests: write/");
    workflow_mutant("persisted-token", "bench-run.yml", "/^  native:/,$s/persist-credentials: false/persist-credentials: true/");
    workflow_mutant("no-preflight", "bench-run.yml", "s@.*bench-request.* preflight .*@run: true@");
    workflow_mutant("bypass-claim", "bench-run.yml", "/^  native:/,$s/needs.claim.outputs.admitted == 'true'/true/");
    workflow_mutant("bypass-install", "bench-run.yml", "/^  native:/,$s/needs.install-zen5.result == 'success'/true/");
    workflow_mutant("install-without-producer", "bench-run.yml", "s/if: needs.prepare-zen5.result == 'success'/if: true/");
    workflow_mutant("candidate-control", "bench-run.yml", "/^  native:/,$s/needs.resolve.outputs.controller/github.event.pull_request.head.sha/");
    workflow_mutant("automatic-hardware", "bench-run.yml", "/^on:$/a\\  pull_request: {}");
    workflow_mutant("bypass-probe", "bench-request.yml", "s/if: needs.probe.outputs.eligible == 'true'/if: true/");
    workflow_mutant("no-probe-pin", "bench-request.yml", "/BENCH_PROBE_PIN:/d");
    workflow_mutant("untrusted-pending-slot", "bench-request.yml", "/^  probe:$/a\\    concurrency: unsafe-pr-slot");
    workflow_mutant("hardware-reporter", "bench-report.yml", "s/runs-on: ubuntu-26.04/runs-on: self-hosted/");
    // Each would drop a reader that a request may need, or start one for nothing (#6529).
    workflow_mutant("reader-any-skip", "bench-report.yml", "s/endsWith(github.*'))/true)/");
    workflow_mutant("reader-any-marked", "bench-report.yml", "/workflow_run.conclusion == 'skipped'/d");
    workflow_mutant("reader-any-attempt", "bench-report.yml", "/workflow_run.run_attempt == 1/d");
    workflow_mutant("reader-success-only", "bench-report.yml", "s/!(github.event.workflow_run.path == .*/github.event.workflow_run.conclusion == 'success' \\&\\& !(github.event.workflow_run.path == '.github\\/workflows\\/bench-run.yml' \\&\\&/");
    workflow_mutant("reader-every-chain", "bench-report.yml", "s/== 'skipped'/== 'never'/");
    workflow_mutant("marker-any-command", "bench-run.yml", "s/^run-name: .*/run-name: Bench request ${{ github.event.workflow_run.id }} no-request-v1/");
    workflow_mutant("marker-any-attempt", "bench-run.yml", "/^run-name:/s/ && github.event.workflow_run.run_attempt == 1//");
    workflow_mutant("marker-not-success", "bench-run.yml", "/^run-name:/s/conclusion == 'skipped'/conclusion != 'success'/");
    workflow_mutant("no-marker", "bench-run.yml", "/^run-name:/s/ no-request-v1//");
}

static void run_qualification_checks(void)
{
    char qualification[4096];
    format_text(qualification, sizeof(qualification), "%s/qualification", work);
    must(sh("cc -std=c17 -O2 -Wall -Wextra -Werror src/buster/tools/ci/qualification.c -o \"%s\"", qualification), "compile qualification");
    const char* events[] = { "pull_request", "merge_group" };
    for (size_t i = 0; i < 2; i += 1)
    {
        const char* event = events[i];
        const char* fuzz = strcmp(event, "merge_group") == 0 ? "success" : "skipped";
        const char* coverage = strcmp(event, "merge_group") == 0 ? "success" : "skipped";
        // The other hosts' jobs run on a candidate and must be skipped on a pull request.
        const char* hosts = strcmp(event, "merge_group") == 0 ? "success" : "skipped";
        export_env("EVENT_NAME", event);
        export_env("PR_DRAFT", "false");
        export_env("CODE_CHANGED", "true");
        export_env("PURPOSE", "");
        export_env("HARDWARE", "skip");
        export_env("CHANGES_RESULT", "success");
        export_env("SIZE_RESULT", "success");
        export_env("DCO_RESULT", "success");
        export_env("EVIDENCE_RESULT", "success");
        export_env("GLUE_RESULT", "success");
        export_env("GLUE_SELECTED", "true");
        export_env("PERFORMANCE_RESULT", "success");
        export_env("PERFORMANCE_SELECTED", "true");
        export_env("ANALYZER_RESULT", "success");
        export_env("TEST_RESULT", "success");
        export_env("WAVEFRONT_RESULT", "success");
        export_env("HOSTS_RESULT", hosts);
        export_env("FUZZ_RESULT", fuzz);
        export_env("BENCHMARK_RESULT", "skipped");
        export_env("COVERAGE_RESULT", coverage);
        if (sh("\"%s\" > \"%s/qualification.log\" 2>&1", qualification, work) != 0)
        {
            fail_fixture("%s: hosted correctness unexpectedly required hardware", event);
        }
        checked();
        export_env("TEST_RESULT", "failure");
        if (sh("\"%s\" > \"%s/qualification.log\" 2>&1", qualification, work) == 0)
        {
            fail_fixture("%s: failed hosted tests were excused", event);
        }
        checked();
        const char* wavefront_results[] = { "failure", "skipped" };
        for (size_t j = 0; j < 2; j += 1)
        {
            export_env("TEST_RESULT", "success");
            export_env("WAVEFRONT_RESULT", wavefront_results[j]);
            if (sh("\"%s\" > \"%s/qualification.log\" 2>&1", qualification, work) == 0)
            {
                fail_fixture("%s: wavefront gates %s were excused", event, wavefront_results[j]);
            }
            checked();
        }
        export_env("WAVEFRONT_RESULT", "success");
        const char* hosts_results[] = { "failure", strcmp(event, "merge_group") == 0 ? "skipped" : "success" };
        for (size_t j = 0; j < 2; j += 1)
        {
            export_env("HOSTS_RESULT", hosts_results[j]);
            if (sh("\"%s\" > \"%s/qualification.log\" 2>&1", qualification, work) == 0)
            {
                fail_fixture("%s: other hosts %s passed for it", event, hosts_results[j]);
            }
            checked();
        }
        export_env("HOSTS_RESULT", hosts);
    }
}

int main(int argc, char** argv)
{
    if (argc > 2 || (argc == 2 && strcmp(argv[1], "--policy-only") != 0))
    {
        fail_fixture("usage: src/tests/tools/ci/bench-request.c [--policy-only]");
    }
    bool policy_only = argc == 2;
    if (getcwd(root, sizeof(root)) == NULL)
    {
        return 1;
    }
    char template[] = "/tmp/bench-request-fixtures.XXXXXX";
    if (mkdtemp(template) == NULL)
    {
        return 1;
    }
    format_text(work, sizeof(work), "%s", template);
    atexit(cleanup_fixture);
    char reader_cache[4096];
    format_text(reader_cache, sizeof(reader_cache), "%s/reader-cache", work);
    if (setenv("BENCH_READER_CACHE", reader_cache, 1) != 0)
    {
        return 1;
    }
    char sanitizer[4096];
    format_text(sanitizer, sizeof(sanitizer), "%s/bench-sanitize", work);
    pid_t sanitize_build = start_sh("cc -std=c17 -O1 -g -Wall -Wextra -Werror -fno-strict-aliasing -fsanitize=address,undefined -fno-sanitize-recover=all src/buster/tools/ci/bench.c -o \"%s\"", sanitizer);
    char bench[4096];
    format_text(bench, sizeof(bench), "%s/bench", work);
    must(sh("cc -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/buster/tools/ci/bench.c -o \"%s\"", bench), "compile bench");
    must(sh("\"%s\" --self-test --root \"%s\"", bench, root), "bench self-test");
    if (wait_status(sanitize_build) != 0)
    {
        fail_fixture("the sanitized bench build failed");
    }
    const char* asan = getenv("ASAN_OPTIONS");
    if (asan == NULL || asan[0] == 0)
    {
        setenv("ASAN_OPTIONS", "detect_leaks=1:abort_on_error=1", 1);
    }
    if (setenv("UBSAN_OPTIONS", "halt_on_error=1", 1) != 0)
    {
        return 1;
    }
    must(sh("\"%s\" --self-test --root \"%s\"", sanitizer, root), "sanitized bench self-test");
    run_policy();
    if (policy_only)
    {
        printf("bench-request fixtures: %u independent policy checks passed\n", checks);
        return 0;
    }
    setup_api();
    run_probe_and_requests();
    run_requests();
    run_admit_cases();
    run_worker_stages();
    run_report_cases();
    run_workflow_checks();
    run_qualification_checks();
    printf("bench-request fixtures: %u independent policy and request-boundary checks passed\n", checks);
    return 0;
}
