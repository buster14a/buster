// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// --opt-verify=FILE (#6014): one record of wf_objrecord.h's for each object that buster-wf-opt writes, which says how many
// of its functions the IR verifier and the B2 checker accepted, and why the others have -O0's code. An object alone can't
// show either. A rejection fails the unit, so it leaves neither an object nor a record.
//
// The hash is of the file as it is after the object was written, not of what the engine meant to write. Only a compile with
// this option runs any of this. It uses system calls and snprintf, since the driver runs before glibc has started
// (wf_cc_start.c).
#pragma once

#include "wf_objrecord.h"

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

// Empties the record file before anything is compiled, so that a failed compile leaves no older run's records in it.
BUSTER_WF_COLD static bool wf_opt_record_open(const WfOptCfg* cfg)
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
    r->run.tool = "buster-wf-opt --opt-verify";
    r->run.rules = BUSTER_WF_OPT_VERIFY_RULES;
    r->fd = wf_opt_record_hash("/proc/self/exe", r->run.tool_sha256) ? open(cfg->record_path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0666) : -1;
    memcpy(r->run.producer_sha256, r->run.tool_sha256, sizeof(r->run.producer_sha256));
    return r->fd >= 0;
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
        fprintf(stderr, "buster-wf-opt: error: %s of '%s'\n", hashed ? "can't write the record" : "no regular file to read back for the record", path);
    }
    memset(&r->unit, 0, sizeof(r->unit));
    return ok;
}
