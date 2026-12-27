// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// An outage drill's network: resolve the named hosts, and with --apt the apt closure hosts, to loopback only,
// optionally rejecting plain HTTP, and verify no host stays reachable. BUSTER_HOSTS_FILE edits a table only.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <limits.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

typedef struct HostList HostList;
struct HostList
{
    char** items;
    size_t count;
    size_t capacity;
};

static char table_path[PATH_MAX];

static void cleanup_table(void)
{
    if (table_path[0] != 0)
    {
        (void)unlink(table_path);
    }
}

static void remove_table_handler(int signal_number)
{
    if (table_path[0] != 0)
    {
        (void)unlink(table_path);
    }
    _exit(128 + signal_number);
}

static void install_handlers(void)
{
    struct sigaction action;
    memset(&action, 0, sizeof(action));
    action.sa_handler = remove_table_handler;
    sigemptyset(&action.sa_mask);
    (void)sigaction(SIGINT, &action, NULL);
    (void)sigaction(SIGTERM, &action, NULL);
    (void)sigaction(SIGHUP, &action, NULL);
}

static bool list_push(HostList* list, const char* item)
{
    bool ok = list->count < list->capacity;
    if (!ok)
    {
        size_t capacity = list->capacity == 0 ? 32 : list->capacity * 2;
        char** grown = realloc(list->items, capacity * sizeof(char*));
        ok = grown != NULL;
        if (ok)
        {
            list->items = grown;
            list->capacity = capacity;
        }
    }
    if (ok)
    {
        char* copy = strdup(item);
        ok = copy != NULL;
        if (ok)
        {
            list->items[list->count++] = copy;
        }
    }
    return ok;
}

static int compare_strings(const void* left, const void* right)
{
    const char* a = *(const char* const*)left;
    const char* b = *(const char* const*)right;
    return strcmp(a, b);
}

static void free_list(HostList* list)
{
    for (size_t i = 0; i < list->count; i += 1)
    {
        free(list->items[i]);
    }
    free(list->items);
    list->items = NULL;
    list->count = 0;
    list->capacity = 0;
}

static int status_code(int raw)
{
    return raw < 0 ? 1 : WIFEXITED(raw) ? WEXITSTATUS(raw) : WIFSIGNALED(raw) ? 128 + WTERMSIG(raw) : 1;
}

static int run_argv(char** arguments, bool suppress_stdout, bool suppress_stderr)
{
    pid_t child = fork();
    int result = 1;
    if (child == 0)
    {
        if (suppress_stdout)
        {
            int fd = open("/dev/null", O_WRONLY);
            if (fd >= 0)
            {
                (void)dup2(fd, STDOUT_FILENO);
                close(fd);
            }
        }
        if (suppress_stderr)
        {
            int fd = open("/dev/null", O_WRONLY);
            if (fd >= 0)
            {
                (void)dup2(fd, STDERR_FILENO);
                close(fd);
            }
        }
        execvp(arguments[0], arguments);
        _exit(127);
    }
    if (child > 0)
    {
        int raw = 0;
        pid_t waited = -1;
        do
        {
            waited = waitpid(child, &raw, 0);
        }
        while (waited < 0 && errno == EINTR);
        if (waited == child)
        {
            result = status_code(raw);
        }
    }
    return result;
}

static bool valid_host(const char* host)
{
    size_t length = strlen(host);
    bool valid = length > 0;
    for (size_t i = 0; valid && i < length; i += 1)
    {
        char c = host[i];
        bool alnum = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
        valid = alnum || (i > 0 && i + 1 < length && (c == '.' || c == '-'));
    }
    return valid;
}

static char* lower_copy(const char* text)
{
    size_t length = strlen(text);
    char* copy = malloc(length + 1);
    if (copy != NULL)
    {
        for (size_t i = 0; i <= length; i += 1)
        {
            copy[i] = (char)tolower((unsigned char)text[i]);
        }
    }
    return copy;
}

static bool host_in_list(const HostList* list, const char* host)
{
    char* lower = lower_copy(host);
    bool found = false;
    for (size_t i = 0; lower != NULL && !found && i < list->count; i += 1)
    {
        found = strcmp(list->items[i], lower) == 0;
    }
    free(lower);
    return found;
}

static bool add_url_host(HostList* hosts, const char* start, size_t count)
{
    const char* at = NULL;
    for (size_t i = 0; i < count; i += 1)
    {
        if (start[i] == '@')
        {
            at = start + i;
        }
    }
    if (at != NULL)
    {
        count -= (size_t)(at + 1 - start);
        start = at + 1;
    }
    char port_suffix[32];
    size_t digits = 0;
    while (digits < count && digits < sizeof(port_suffix) - 1 && isdigit((unsigned char)start[count - 1 - digits]))
    {
        digits += 1;
    }
    if (digits > 0 && count > digits && start[count - digits - 1] == ':')
    {
        count -= digits + 1;
    }
    char host[512];
    bool ok = count > 0 && count < sizeof(host);
    if (ok)
    {
        memcpy(host, start, count);
        host[count] = 0;
        ok = list_push(hosts, host);
    }
    return ok;
}

static bool scan_apt_file(HostList* hosts, const char* path)
{
    FILE* file = fopen(path, "r");
    bool ok = file != NULL;
    if (file != NULL)
    {
        char* line = NULL;
        size_t capacity = 0;
        ssize_t length = 0;
        while (ok && (length = getline(&line, &capacity, file)) >= 0)
        {
            const char* at = line;
            if (*at == ' ' || *at == '\t')
            {
                while (*at == ' ' || *at == '\t')
                {
                    at += 1;
                }
            }
            if (*at == '#')
            {
                continue;
            }
            for (size_t i = 0; ok && i < (size_t)length; i += 1)
            {
                size_t prefix = 0;
                if (strncmp(line + i, "https://", 8) == 0)
                {
                    prefix = 8;
                }
                else if (strncmp(line + i, "http://", 7) == 0)
                {
                    prefix = 7;
                }
                if (prefix > 0)
                {
                    size_t end = i + prefix;
                    while (end < (size_t)length)
                    {
                        unsigned char c = (unsigned char)line[end];
                        if (c == '/' || c == '"' || isspace(c))
                        {
                            break;
                        }
                        end += 1;
                    }
                    ok = add_url_host(hosts, line + i + prefix, end - i - prefix);
                    i = end > 0 ? end - 1 : end;
                }
            }
        }
        free(line);
        fclose(file);
    }
    return ok;
}

static bool collect_apt(HostList* hosts)
{
    static const char* const defaults[] = {
        "archive.ubuntu.com", "security.ubuntu.com", "azure.archive.ubuntu.com", "ports.ubuntu.com", "snapshot.ubuntu.com"
    };
    static const char* const fixed_files[] = { "/etc/apt/apt-mirrors.txt", "/etc/apt/sources.list" };
    bool ok = true;
    for (size_t i = 0; ok && i < sizeof(fixed_files) / sizeof(fixed_files[0]); i += 1)
    {
        struct stat info;
        if (stat(fixed_files[i], &info) == 0 && S_ISREG(info.st_mode))
        {
            ok = scan_apt_file(hosts, fixed_files[i]);
        }
    }
    if (ok)
    {
        glob_t matches;
        memset(&matches, 0, sizeof(matches));
        if (glob("/etc/apt/sources.list.d/*", 0, NULL, &matches) == 0)
        {
            for (size_t i = 0; ok && i < matches.gl_pathc; i += 1)
            {
                struct stat info;
                if (stat(matches.gl_pathv[i], &info) == 0 && S_ISREG(info.st_mode))
                {
                    ok = scan_apt_file(hosts, matches.gl_pathv[i]);
                }
            }
        }
        globfree(&matches);
    }
    for (size_t i = 0; ok && i < sizeof(defaults) / sizeof(defaults[0]); i += 1)
    {
        ok = list_push(hosts, defaults[i]);
    }
    return ok;
}

static bool sort_unique(HostList* hosts)
{
    qsort(hosts->items, hosts->count, sizeof(char*), compare_strings);
    size_t output = 0;
    for (size_t i = 0; i < hosts->count; i += 1)
    {
        if (i == 0 || strcmp(hosts->items[i], hosts->items[i - 1]) != 0)
        {
            hosts->items[output++] = hosts->items[i];
        }
        else
        {
            free(hosts->items[i]);
        }
    }
    hosts->count = output;
    return true;
}

static bool append_output(char* out, size_t* length, const char* text)
{
    size_t amount = strlen(text);
    memcpy(out + *length, text, amount);
    *length += amount;
    return true;
}

static void filter_line(const char* input, HostList* down, FILE* output)
{
    size_t length = strlen(input);
    size_t first = 0;
    while (first < length && isspace((unsigned char)input[first]))
    {
        first += 1;
    }
    if (first == length || input[first] == '#')
    {
        (void)fwrite(input, 1, length, output);
        (void)fputc('\n', output);
    }
    else
    {
        char* buffer = strdup(input);
        if (buffer == NULL)
        {
            exit(1);
        }
        char* tokens[4096];
        size_t token_count = 0;
        char* save = NULL;
        char* token = strtok_r(buffer, " \t\r\n", &save);
        while (token != NULL && token_count < 4096)
        {
            tokens[token_count++] = token;
            token = strtok_r(NULL, " \t\r\n", &save);
        }
        if (token_count > 0)
        {
            char* result = malloc(length * 2 + 8);
            bool fit = result != NULL;
            size_t used = 0;
            size_t names = 0;
            if (fit)
            {
                fit = append_output(result, &used, tokens[0]);
            }
            for (size_t i = 1; fit && i < token_count; i += 1)
            {
                if (tokens[i][0] == '#')
                {
                    for (; fit && i < token_count; i += 1)
                    {
                        fit = append_output(result, &used, " ") && append_output(result, &used, tokens[i]);
                    }
                    break;
                }
                if (!host_in_list(down, tokens[i]))
                {
                    fit = append_output(result, &used, " ") && append_output(result, &used, tokens[i]);
                    names += 1;
                }
            }
            if (fit && names > 0)
            {
                result[used++] = '\n';
                (void)fwrite(result, 1, used, output);
            }
            free(result);
        }
        free(buffer);
    }
}

static bool write_table(const char* hosts_file, HostList* hosts)
{
    HostList down = { 0 };
    bool ok = true;
    for (size_t i = 0; ok && i < hosts->count; i += 1)
    {
        char* lower = lower_copy(hosts->items[i]);
        ok = lower != NULL && list_push(&down, lower);
        free(lower);
    }
    char template[] = "/tmp/hosts-down.XXXXXX";
    int descriptor = ok ? mkstemp(template) : -1;
    FILE* output = descriptor >= 0 ? fdopen(descriptor, "wb") : NULL;
    if (output == NULL)
    {
        if (descriptor >= 0)
        {
            close(descriptor);
            (void)unlink(template);
        }
        ok = false;
    }
    else
    {
        snprintf(table_path, sizeof(table_path), "%s", template);
        FILE* input = fopen(hosts_file, "r");
        if (input == NULL)
        {
            ok = false;
        }
        else
        {
            char* line = NULL;
            size_t capacity = 0;
            ssize_t length = 0;
            while (ok && (length = getline(&line, &capacity, input)) >= 0)
            {
                if (length > 0 && line[length - 1] == '\n')
                {
                    line[--length] = 0;
                }
                filter_line(line, &down, output);
            }
            free(line);
            fclose(input);
        }
        if (ok)
        {
            for (size_t i = 0; i < hosts->count; i += 1)
            {
                fprintf(output, "127.0.0.1 %s\n::1 %s\n", hosts->items[i], hosts->items[i]);
            }
        }
        ok = fclose(output) == 0 && ok;
        if (!ok)
        {
            (void)unlink(table_path);
            table_path[0] = 0;
        }
    }
    free_list(&down);
    return ok;
}

static int hosts_down_main(int argc, char** argv)
{
    int result = 0;
    bool apt = false;
    int index = 1;
    if (index < argc && strcmp(argv[index], "--apt") == 0)
    {
        apt = true;
        index += 1;
    }
    HostList hosts = { 0 };
    bool ok = true;
    for (int i = index; ok && i < argc; i += 1)
    {
        ok = list_push(&hosts, argv[i]);
    }
    if (ok && apt)
    {
        ok = collect_apt(&hosts);
    }
    if (ok)
    {
        sort_unique(&hosts);
    }
    if (!ok)
    {
        result = 1;
    }
    else if (hosts.count == 0)
    {
        fputs("hosts-down: no host to take down\n", stderr);
        result = 2;
    }
    else
    {
        for (size_t i = 0; ok && i < hosts.count; i += 1)
        {
            if (!valid_host(hosts.items[i]))
            {
                fprintf(stderr, "hosts-down: invalid host %s\n", hosts.items[i]);
                ok = false;
                result = 2;
            }
        }
        const char* configured = getenv("BUSTER_HOSTS_FILE");
        bool table_only = configured != NULL && configured[0] != 0;
        const char* hosts_file = table_only ? configured : "/etc/hosts";
        if (ok)
        {
            install_handlers();
            atexit(cleanup_table);
            ok = write_table(hosts_file, &hosts);
            if (!ok)
            {
                result = 1;
            }
            else
            {
                char* arguments[] = { "sudo", "cp", "--", table_path, (char*)hosts_file, NULL };
                int status = run_argv(arguments, false, false);
                ok = status == 0;
                if (!ok)
                {
                    result = status;
                }
            }
        }
        if (ok && !table_only)
        {
            if (apt)
            {
                char* reject_arguments[] = {
                    "sudo", "iptables", "-I", "OUTPUT", "-p", "tcp", "--dport", "80", "!", "-d", "169.254.0.0/16",
                    "-j", "REJECT", "--reject-with", "tcp-reset", NULL
                };
                int status = run_argv(reject_arguments, false, false);
                if (status != 0)
                {
                    result = status;
                    ok = false;
                }
                else
                {
                    char* reject6_arguments[] = {
                        "sudo", "ip6tables", "-I", "OUTPUT", "-p", "tcp", "--dport", "80", "-j", "REJECT",
                        "--reject-with", "tcp-reset", NULL
                    };
                    if (run_argv(reject6_arguments, false, false) != 0)
                    {
                        puts("hosts-down: no ip6tables; the hosts above still resolve to ::1 alone");
                    }
                }
            }
            for (size_t i = 0; ok && i < hosts.count; i += 1)
            {
                const char* schemes[2] = { "https", "http" };
                for (size_t s = 0; ok && s < 2; s += 1)
                {
                    char url[1024];
                    snprintf(url, sizeof(url), "%s://%s/", schemes[s], hosts.items[i]);
                    char* curl_arguments[] = { "curl", "--silent", "--max-time", "10", "--output", "/dev/null", url, NULL };
                    if (run_argv(curl_arguments, true, true) == 0)
                    {
                        printf("::error::%s is still reachable\n", url);
                        ok = false;
                        result = 1;
                    }
                }
            }
            if (ok)
            {
                printf("Down:");
                for (size_t i = 0; i < hosts.count; i += 1)
                {
                    printf(" %s", hosts.items[i]);
                }
                putchar('\n');
            }
        }
    }
    free_list(&hosts);
    return result;
}

int main(int argc, char** argv)
{
    return hosts_down_main(argc, argv);
}
