// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// GitHub's custom shell passes its unmodified step script as the one argument.
// campaign.c owns the deadline, raw output, signals and descendant cleanup.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

static void fail(void)
{
    exit(1);
}

static const char* require_env(const char* name)
{
    const char* value = getenv(name);
    if (value == NULL || value[0] == 0)
    {
        fail();
    }
    return value;
}

static void exit_status(int status)
{
    exit(status);
}

static bool valid_case(const char* value)
{
    return strlen(value) == 4 && value[0] == 'c' &&
           value[1] >= '0' && value[1] <= '9' && value[2] >= '0' && value[2] <= '9' &&
           value[3] >= '0' && value[3] <= '9';
}

static bool write_file(const char* path, const char* data, size_t length)
{
    FILE* file = fopen(path, "wb");
    bool ok = file != NULL;
    if (file != NULL)
    {
        ok = length == 0 || fwrite(data, 1, length, file) == length;
        ok = fclose(file) == 0 && ok;
    }
    return ok;
}

static char* read_file(const char* path, size_t* length)
{
    FILE* file = fopen(path, "rb");
    char* data = NULL;
    size_t count = 0;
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
                    count = fread(data, 1, (size_t)size, file);
                    data[count] = 0;
                }
            }
        }
        fclose(file);
    }
    if (length != NULL)
    {
        *length = count;
    }
    return data;
}

static bool hash_file(const char* path, char hex[65])
{
    int descriptors[2];
    bool ok = pipe(descriptors) == 0;
    pid_t child = -1;
    if (ok)
    {
        child = fork();
        if (child == 0)
        {
            close(descriptors[0]);
            if (dup2(descriptors[1], STDOUT_FILENO) < 0)
            {
                _exit(127);
            }
            close(descriptors[1]);
            char* arguments[] = { "sha256sum", (char*)path, NULL };
            execvp(arguments[0], arguments);
            _exit(127);
        }
        close(descriptors[1]);
        if (child < 0)
        {
            close(descriptors[0]);
            ok = false;
        }
        else
        {
            char buffer[256];
            size_t got = 0;
            while (got + 1 < sizeof(buffer))
            {
                ssize_t chunk = read(descriptors[0], buffer + got, sizeof(buffer) - 1 - got);
                if (chunk > 0)
                {
                    got += (size_t)chunk;
                }
                else if (chunk < 0 && errno == EINTR)
                {
                    continue;
                }
                else
                {
                    break;
                }
            }
            close(descriptors[0]);
            buffer[got] = 0;
            int status = 0;
            pid_t waited = -1;
            do
            {
                waited = waitpid(child, &status, 0);
            }
            while (waited < 0 && errno == EINTR);
            ok = waited == child && WIFEXITED(status) && WEXITSTATUS(status) == 0 && got >= 64;
            if (ok)
            {
                memcpy(hex, buffer, 64);
                hex[64] = 0;
            }
            else
            {
                hex[0] = 0;
            }
        }
    }
    return ok;
}

int main(int argc, char** argv)
{
    int result = 0;
    if (argc != 2)
    {
        exit_status(1);
    }
    char script[PATH_MAX];
    if (realpath(argv[1], script) == NULL)
    {
        exit_status(1);
    }
    const char* tree = require_env("BUSTER_CAMPAIGN_TREE");
    if (chdir(tree) != 0)
    {
        exit_status(1);
    }
    const char* case_value = getenv("BUSTER_CAMPAIGN_CASE");
    if (case_value == NULL || case_value[0] == 0)
    {
        const char* directory = require_env("BUSTER_CAMPAIGN_DIRECTORY");
        char prepare_temp[PATH_MAX];
        int length = snprintf(prepare_temp, sizeof(prepare_temp), "%s/prepare-tmp", directory);
        if (length < 0 || (size_t)length >= sizeof(prepare_temp))
        {
            exit_status(1);
        }
        if (setenv("RUNNER_TEMP", prepare_temp, 1) != 0)
        {
            exit_status(1);
        }
        char* arguments[] = { "bash", "--noprofile", "--norc", "-e", "-o", "pipefail", script, NULL };
        execvp(arguments[0], arguments);
        exit_status(errno == ENOENT ? 127 : 126);
    }
    const char* temporary = require_env("BUSTER_CAMPAIGN_TEMP");
    if (setenv("RUNNER_TEMP", temporary, 1) != 0 || setenv("BUSTER_EXIT_HELPER", "0", 1) != 0)
    {
        exit_status(1);
    }
    if (!valid_case(case_value))
    {
        exit_status(1);
    }
    char retained[PATH_MAX];
    int retained_length = snprintf(retained, sizeof(retained), "%s/%s.command.sh", temporary, case_value);
    if (retained_length < 0 || (size_t)retained_length >= sizeof(retained))
    {
        exit_status(1);
    }
    int descriptor = open(retained, O_WRONLY | O_CREAT | O_EXCL, 0666);
    if (descriptor < 0)
    {
        exit_status(1);
    }
    close(descriptor);
    size_t script_length = 0;
    char* script_data = read_file(script, &script_length);
    if (script_data == NULL || !write_file(retained, script_data, script_length))
    {
        free(script_data);
        exit_status(1);
    }
    free(script_data);
    char digest[65];
    if (!hash_file(retained, digest))
    {
        exit_status(1);
    }
    const char* tool = require_env("BUSTER_CAMPAIGN_TOOL");
    const char* directory = require_env("BUSTER_CAMPAIGN_DIRECTORY");
    const char* block = require_env("BUSTER_CAMPAIGN_BLOCK");
    const char* attempt = require_env("BUSTER_CAMPAIGN_ATTEMPT");
    char contract[PATH_MAX];
    char state[PATH_MAX];
    if (snprintf(contract, sizeof(contract), "%s/contract.json", directory) < 0 ||
        snprintf(state, sizeof(state), "%s/state", directory) < 0)
    {
        exit_status(1);
    }
    const char* command =
        "printf \"%s  %s\\n\" \"$2\" \"$1\" | sha256sum --check --status; "
        "printf \"BUSTER_CAMPAIGN_SCRIPT %s\\n\" \"$2\"; "
        "exec bash --noprofile --norc -eo pipefail \"$1\"";
    char* arguments[] = {
        (char*)tool, "step", contract, state, (char*)block, (char*)attempt, (char*)case_value,
        "--", "bash", "--noprofile", "--norc", "-e", "-o", "pipefail", "-c", (char*)command,
        "campaign-step", retained, digest, NULL
    };
    execvp(arguments[0], arguments);
    exit_status(errno == ENOENT ? 127 : 126);
    return result;
}
