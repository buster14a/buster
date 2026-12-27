// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// --opt-verify=FILE (#6014): one record of compiler/opt/cli_objrecord.h's for each object that buster-opt writes, which
// says how many of its functions the IR verifier and the B2 checker accepted, and why the others have -O0's code. An
// object alone can't show either. A rejection fails the unit, so it leaves neither an object nor a record.
//
// The hash is of the file as it is after the object was written, not of what the engine meant to write. Only a compile with
// this option runs any of this. It uses system calls and snprintf, since the driver runs before glibc has started
// (app/cc_start.c).
#pragma once

#include "cli_objrecord.h"

typedef struct WfOptRecord WfOptRecord;
struct WfOptRecord
{
    int fd;
    WfRecordRun run;
    WfRecord unit; // the one being compiled
    char mode[16];
    char self[BUSTER_WF_CLI_PATH_MAX];
    char text[BUSTER_WF_RECORD_TEXT];
};

static WfOptRecord wf_opt_record;

// Hashes the regular file at PATH, which may not be empty.
BUSTER_WF_COLD static bool wf_opt_record_hash(const char* path, char out[65])
{
    bool ok = false;
    const int fd = open(path, O_RDONLY | O_CLOEXEC);
    struct stat st;
    if (fd >= 0 && fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0)
    {
        void* const data = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE | MAP_POPULATE, fd, 0);
        ok = data != MAP_FAILED;
        if (ok)
        {
            wf_sha256_hex((const uint8_t*)data, (uint64_t)st.st_size, out);
            (void)munmap(data, (size_t)st.st_size);
        }
    }
    if (fd >= 0)
    {
        (void)close(fd);
    }
    return ok;
}

// The name of IN_FILE's object without -o, at BUF, as wf_cli_remove_failed_input has it.
static const char* wf_opt_default_object(const char* in_file, char buf[1024])
{
    const char* const slash = strrchr(in_file, '/');
    const char* const base = slash != NULL ? slash + 1 : in_file;
    size_t blen = strlen(base);
    if (blen >= 2u && base[blen - 2u] == '.' && base[blen - 1u] == 'c')
    {
        blen -= 2u;
    }
    (void)wf_str_put(buf, 1024u, wf_str_put(buf, 1024u, 0u, base, (uint32_t)blen), ".o", 2u);
    return buf;
}

// PATH if it leads to the file that RECORD describes, or if nobody can say that it doesn't: SAME has which. Else NULL.
BUSTER_WF_COLD_END static const char* wf_opt_record_hit(const struct stat* record, const char* path, WfSameFile* same)
{
    *same = path[0] != '\0' ? wf_is_file_cold(path, record) : WF_FILE_OTHER;
    return *same != WF_FILE_OTHER ? path : NULL;
}

// The input, object or depfile of the command line that is the file RECORD describes too, or may be, as SAME says; or NULL.
// DEP has room for a depfile's name.
BUSTER_WF_COLD static const char* wf_opt_record_collision(const WfCli* cli, const struct stat* record, char dep[BUSTER_WF_CLI_PATH_MAX + 32u], WfSameFile* same)
{
    static char object[1024];
    const char* found = NULL;
    for (uint32_t i = 0u; i < cli->include_count && found == NULL; i += 1u)
    {
        found = wf_opt_record_hit(record, cli->includes[i], same);
    }
    for (uint32_t i = 0u; i < cli->in_count && found == NULL; i += 1u)
    {
        const char* const out = cli->out_path != NULL ? cli->out_path : wf_opt_default_object(cli->in_files[i], object);
        dep[0] = '\0';
        if (cli->dep_write)
        {
            wf_cli_dep_path(cli, out, dep, BUSTER_WF_CLI_PATH_MAX + 32u);
        }
        found = wf_opt_record_hit(record, cli->in_files[i], same);
        found = found != NULL ? found : wf_opt_record_hit(record, out, same);
        found = found != NULL ? found : wf_opt_record_hit(record, dep, same);
    }
    return found;
}

// Opens the record file and empties it before anything is compiled, so that a failed compile leaves no older run's records in
// it. False, after a message, when it can't. A file that the compile reads or writes too is refused before it is emptied: the
// record file exists by then, so any name of it leads to the same inode. That is an error of the command line, which like the
// others changes no file.
BUSTER_WF_COLD static bool wf_opt_record_open(const WfCli* cli, const WfOptCfg* cfg)
{
    static const char* const levels[] = {
        [WF_OPT_O0] = "O0", [WF_OPT_O1] = "O1", [WF_OPT_O2] = "O2", [WF_OPT_O3] = "O3", [WF_OPT_OS] = "Os", [WF_OPT_OZ] = "Oz", [WF_OPT_OG] = "Og",
    };
    WfOptRecord* const r = &wf_opt_record;
    snprintf(r->mode, sizeof(r->mode), "%s%s", levels[cfg->opt_level], cfg->opt_strict ? "-strict" : "");
    const long length = wf_sys_readlinkat(AT_FDCWD, "/proc/self/exe", r->self, sizeof(r->self) - 1u);
    r->self[length > 0 ? length : 0] = '\0';
    r->run.producer = r->self;
    r->run.mode = r->mode;
    r->run.tool = "buster-opt --opt-verify";
    r->run.rules = BUSTER_WF_OPT_VERIFY_RULES;
    const bool hashed = wf_opt_record_hash("/proc/self/exe", r->run.tool_sha256);
    memcpy(r->run.producer_sha256, r->run.tool_sha256, sizeof(r->run.producer_sha256));
    r->fd = hashed ? open(cfg->record_path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0666) : -1;
    const bool made = r->fd >= 0;
    if (hashed && !made)
    {
        r->fd = open(cfg->record_path, O_WRONLY | O_CREAT | O_CLOEXEC, 0666);
    }
    static char dep[BUSTER_WF_CLI_PATH_MAX + 32u];
    struct stat st;
    const bool opened = r->fd >= 0 && fstat(r->fd, &st) == 0;
    WfSameFile same = WF_FILE_OTHER;
    const char* const other = opened ? wf_opt_record_collision(cli, &st, dep, &same) : NULL;
    const bool ok = opened && other == NULL && (!S_ISREG(st.st_mode) || ftruncate(r->fd, 0) == 0);
    if (other != NULL)
    {
        if (made)
        {
            (void)unlink(cfg->record_path);
        }
        fprintf(stderr, "buster-opt: error: --opt-verify=%s %s the same file as '%s'\n", cfg->record_path, same == WF_FILE_SAME ? "names" : "may name", other);
    }
    else if (!ok)
    {
        wf_cli_remove_failed_input(cli, cli->in_count == 1u ? cli->in_files[0] : NULL, cli->out_path);
        fprintf(stderr, "buster-opt: error: can't write '%s'\n", cfg->record_path);
    }
    return ok;
}

// WfOptCtx's fell_back.
BUSTER_WF_COLD static void wf_opt_record_fell_back(const char* name, uint32_t length, const char* why)
{
    char function[sizeof(wf_opt_record.unit.function)];
    snprintf(function, sizeof(function), "%.*s", (int)(length < sizeof(function) ? length : sizeof(function)), name);
    wf_record_fallback(&wf_opt_record.unit, function, why != NULL ? why : "--bisect-fn leaves it out");
}

// Writes the record of the object at PATH, which ENG has just written; false, after a message, when it can't.
BUSTER_WF_COLD static bool wf_opt_record_unit(const WfEngine* eng, const char* path)
{
    WfOptRecord* const r = &wf_opt_record;
    const WfOptUnitStore* const s = &eng->opt->store;
    for (uint32_t i = 0u; i < s->fn_count; i += 1u)
    {
        const uint16_t flags = s->fns[i].flags;
        const bool emitted = (flags & BUSTER_WF_OPT_FN_EMITTED) != 0u;
        r->unit.functions += emitted ? 1u : 0u;
        r->unit.checked += emitted && (flags & (BUSTER_WF_OPT_FN_FELL_BACK_O0 | BUSTER_WF_OPT_FN_VERIFIED)) == BUSTER_WF_OPT_FN_VERIFIED ? 1u : 0u;
    }
    const bool hashed = wf_opt_record_hash(path, r->unit.object_sha256);
    const size_t length = hashed ? wf_record_text(r->text, sizeof(r->text), &r->run, path, &r->unit) : 0u;
    size_t at = 0u;
    ssize_t n = 1;
    while (at < length && n > 0)
    {
        n = write(r->fd, r->text + at, length - at);
        at += n > 0 ? (size_t)n : 0u;
    }
    const bool ok = length != 0u && at == length;
    if (!ok)
    {
        fprintf(stderr, "buster-opt: error: %s of '%s'\n", hashed ? "can't write the record" : "no regular file to read back for the record", path);
    }
    memset(&r->unit, 0, sizeof(r->unit));
    return ok;
}
