// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Batch manifest protocol for the wavefront drivers (#5307).
//
// A submission uses one validated command-line option set and names explicit per-entry destinations. Two input
// encodings are accepted:
//  - Binary length-delimited (WFMAN001): an 8-byte magic, little-endian job count and reserved word, then one
//    length-delimited record per job with five length-prefixed fields: source, object, depfile destination,
//    depfile make target and request ID. Field length includes no terminator; paths and IDs may contain any byte
//    except NUL.
//  - GNU Make text (first non-blank line "#buster-wf-manifest-v1"): blank lines and five "key value" lines per
//    job: "job <id>", "src <source>", "obj <object>", "dep <depfile>", "target <depfile target>". GNU Make's
//    $(file >>manifest,...) writes these lines with spaces and special characters untouched.
//
// Both encodings are bounded in bytes (16 MiB), jobs (16,384), path length (4,095) and request ID length (1,024).
// Destinations are checked for duplicates after lexical normalization, parent-directory identity and existing-file
// identity, so aliases such as a.o, ./a.o, sub/../a.o or symlinked directories collide. Entries compile in order
// with one engine; a failure removes that unit's object and depfile, marks later entries unstarted and exits
// nonzero. --manifest-report writes a length-delimited WFREP001 report: magic, job count, then each entry as a
// length-delimited record holding request ID, status (0 OK, 1 FAILED, 2 UNSTARTED) and framed diagnostic text.

#define BUSTER_WF_MANIFEST_MAGIC "WFMAN001"
#define BUSTER_WF_MANIFEST_TEXT_HEADER "#buster-wf-manifest-v1"
#define BUSTER_WF_MANIFEST_REPORT_MAGIC "WFREP001"
#define BUSTER_WF_MANIFEST_MAGIC_LEN 8u
#define BUSTER_WF_MANIFEST_MAX_BYTES (16u << 20)
#define BUSTER_WF_MANIFEST_MAX_JOBS 16384u
#define BUSTER_WF_MANIFEST_MAX_ID 1024u
#define BUSTER_WF_MANIFEST_FIELDS 5u
#define BUSTER_WF_MANIFEST_STATUS_OK 0u
#define BUSTER_WF_MANIFEST_STATUS_FAILED 1u
#define BUSTER_WF_MANIFEST_STATUS_UNSTARTED 2u
#define BUSTER_WF_MANIFEST_REPORT_BUFFER 65536u

typedef struct WfManifestJob WfManifestJob;
struct WfManifestJob
{
    const char* source;
    const char* object;
    const char* dep_path;
    const char* dep_target;
    const char* request_id;
    uint32_t source_len;
    uint32_t object_len;
    uint32_t dep_path_len;
    uint32_t dep_target_len;
    uint32_t request_id_len;
    uint32_t status;
    const char* diagnostic;
    uint32_t diagnostic_len;
};

typedef struct WfManifest WfManifest;
struct WfManifest
{
    WfManifestJob* jobs;
    uint8_t* jobs_map;
    uint64_t jobs_map_len;
    uint32_t job_count;
    bool any_dep;
    uint8_t* raw;
    uint64_t raw_len;
    uint64_t raw_map_len;
    uint8_t* pool;
    uint64_t pool_len;
    uint64_t pool_cap;
};

typedef struct WfManifestDest WfManifestDest;
struct WfManifestDest
{
    const char* canon;
    const char* base;
    uint32_t canon_len;
    uint32_t base_len;
    uint32_t parent_len;
    uint64_t canon_hash;
    uint64_t dir_dev;
    uint64_t dir_ino;
    uint64_t dir_hash;
    uint64_t file_dev;
    uint64_t file_ino;
    bool has_dir;
    bool has_file;
    bool is_input;
};

typedef struct WfManifestCheck WfManifestCheck;
struct WfManifestCheck
{
    WfManifestDest* dests;
    uint32_t* canon_slots;
    uint32_t* parent_slots;
    uint32_t* dir_slots;
    uint32_t* inode_slots;
    uint32_t mask;
    uint32_t dest_count;
    uint32_t max_dests;
    char* canon_pool;
    uint64_t canon_cap;
    uint64_t canon_used;
    const char* cwd;
    uint32_t cwd_len;
};

typedef struct WfManifestReport WfManifestReport;
struct WfManifestReport
{
    int fd;
    uint32_t used;
    bool ok;
    uint8_t buf[BUSTER_WF_MANIFEST_REPORT_BUFFER];
};

static WfManifestReport wf_manifest_report_writer;

static inline uint32_t wf_manifest_u32(const uint8_t* p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline void wf_manifest_put_u32(uint8_t* p, uint32_t value)
{
    p[0] = (uint8_t)(value & 255u);
    p[1] = (uint8_t)((value >> 8) & 255u);
    p[2] = (uint8_t)((value >> 16) & 255u);
    p[3] = (uint8_t)((value >> 24) & 255u);
}

static inline uint64_t wf_manifest_mix(uint64_t x)
{
    x ^= x >> 33;
    x *= UINT64_C(0xff51afd7ed558ccd);
    x ^= x >> 33;
    x *= UINT64_C(0xc4ceb9fe1a85ec53);
    x ^= x >> 33;
    return x;
}

static inline uint64_t wf_manifest_hash(const char* data, uint32_t len)
{
    uint64_t h = UINT64_C(1469598103934665603);
    for (uint32_t i = 0u; i < len; i += 1u)
    {
        h ^= (uint64_t)(uint8_t)data[i];
        h *= UINT64_C(1099511628211);
    }
    return h;
}

// Appends one field to the manifest's string pool and records it in the job.
BUSTER_WF_COLD static bool wf_manifest_store_field(WfManifest* m, WfManifestJob* job, uint32_t field, const uint8_t* data, uint32_t len, const char** reason)
{
    bool ok = true;
    if (memchr(data, 0, len) != NULL)
    {
        ok = false;
        *reason = "manifest field contains a NUL byte";
    }
    else if (field == 4u ? len > BUSTER_WF_MANIFEST_MAX_ID : len >= BUSTER_WF_CLI_PATH_MAX)
    {
        ok = false;
        *reason = "manifest field exceeds its length limit";
    }
    else if ((field == 0u || field == 1u) && len == 0u)
    {
        ok = false;
        *reason = "manifest source and object paths must not be empty";
    }
    else if (field == 1u && len == 1u && data[0] == '-')
    {
        ok = false;
        *reason = "manifest object path '-' is not supported";
    }
    else if (m->pool_len + (uint64_t)len + 1u > m->pool_cap)
    {
        ok = false;
        *reason = "manifest string storage exhausted";
    }
    else
    {
        char* const text = (char*)(m->pool + m->pool_len);
        memcpy(text, data, len);
        text[len] = '\0';
        m->pool_len += (uint64_t)len + 1u;
        if (field == 0u)
        {
            job->source = text;
            job->source_len = len;
        }
        else if (field == 1u)
        {
            job->object = text;
            job->object_len = len;
        }
        else if (field == 2u)
        {
            job->dep_path = text;
            job->dep_path_len = len;
            m->any_dep = m->any_dep || len != 0u;
        }
        else if (field == 3u)
        {
            job->dep_target = text;
            job->dep_target_len = len;
            m->any_dep = m->any_dep || len != 0u;
        }
        else
        {
            job->request_id = text;
            job->request_id_len = len;
        }
    }
    return ok;
}

// WFMAN001: 8-byte magic, u32 job count, u32 reserved, then count records of u32 record length followed by
// five u32-length-prefixed fields (source, object, dep path, dep target, request ID).
BUSTER_WF_COLD static bool wf_manifest_parse_binary(WfManifest* m, const char** reason)
{
    bool ok = m->raw_len >= 16u;
    const char* failure = "truncated binary manifest header";
    if (ok && (m->raw_len < BUSTER_WF_MANIFEST_MAGIC_LEN || memcmp(m->raw, BUSTER_WF_MANIFEST_MAGIC, BUSTER_WF_MANIFEST_MAGIC_LEN) != 0))
    {
        ok = false;
        failure = "binary manifest magic mismatch";
    }
    if (ok)
    {
        const uint32_t count = wf_manifest_u32(m->raw + 8u);
        const uint32_t reserved = wf_manifest_u32(m->raw + 12u);
        if (count == 0u)
        {
            ok = false;
            failure = "manifest has no jobs";
        }
        else if (count > BUSTER_WF_MANIFEST_MAX_JOBS)
        {
            ok = false;
            failure = "manifest job count exceeds 16384";
        }
        else if (reserved != 0u)
        {
            ok = false;
            failure = "binary manifest reserved word is not zero";
        }
        else
        {
            m->job_count = count;
        }
    }
    uint64_t at = 16u;
    for (uint32_t fi = 0u; ok && fi < m->job_count; fi += 1u)
    {
        if (at + 4u > m->raw_len)
        {
            ok = false;
            failure = "truncated binary manifest record";
        }
        else
        {
            const uint32_t record_len = wf_manifest_u32(m->raw + at);
            const uint64_t body = at + 4u;
            if ((uint64_t)record_len < (uint64_t)BUSTER_WF_MANIFEST_FIELDS * 4u || body + record_len > m->raw_len)
            {
                ok = false;
                failure = "invalid binary manifest record length";
            }
            else
            {
                const uint64_t end = body + record_len;
                uint64_t pos = body;
                WfManifestJob* const job = &m->jobs[fi];
                memset(job, 0, sizeof(*job));
                job->status = BUSTER_WF_MANIFEST_STATUS_UNSTARTED;
                for (uint32_t field = 0u; ok && field < BUSTER_WF_MANIFEST_FIELDS; field += 1u)
                {
                    if (pos + 4u > end)
                    {
                        ok = false;
                        failure = "truncated binary manifest field length";
                    }
                    else
                    {
                        const uint32_t flen = wf_manifest_u32(m->raw + pos);
                        pos += 4u;
                        if ((uint64_t)flen > end - pos)
                        {
                            ok = false;
                            failure = "truncated binary manifest field";
                        }
                        else
                        {
                            ok = wf_manifest_store_field(m, job, field, m->raw + pos, flen, &failure);
                            pos += flen;
                        }
                    }
                }
                if (ok && pos != end)
                {
                    ok = false;
                    failure = "binary manifest record has trailing bytes";
                }
                at = end;
            }
        }
    }
    if (ok && at != m->raw_len)
    {
        ok = false;
        failure = "binary manifest has trailing bytes after its records";
    }
    if (!ok)
    {
        *reason = failure;
    }
    return ok;
}

// GNU Make text manifest: header line followed by five line-oriented fields per job; blank lines are ignored.
BUSTER_WF_COLD static bool wf_manifest_parse_text(WfManifest* m, const char** reason)
{
    bool ok = true;
    const char* failure = NULL;
    bool header = false;
    uint32_t state = 0u;
    const uint32_t header_len = (uint32_t)strlen(BUSTER_WF_MANIFEST_TEXT_HEADER);
    uint64_t at = 0u;
    while (ok && at < m->raw_len)
    {
        uint64_t end = at;
        while (end < m->raw_len && m->raw[end] != '\n')
        {
            end += 1u;
        }
        const uint32_t len = (uint32_t)(end - at);
        const uint8_t* const line = m->raw + at;
        at = end < m->raw_len ? end + 1u : end;
        if (len == 0u)
        {
            continue;
        }
        if (!header)
        {
            if (len == header_len && memcmp(line, BUSTER_WF_MANIFEST_TEXT_HEADER, header_len) == 0)
            {
                header = true;
            }
            else
            {
                ok = false;
                failure = "manifest is neither WFMAN001 binary nor #buster-wf-manifest-v1 text";
            }
        }
        else if (state == 0u)
        {
            if (len >= 4u && memcmp(line, "job ", 4u) == 0)
            {
                if (m->job_count >= BUSTER_WF_MANIFEST_MAX_JOBS)
                {
                    ok = false;
                    failure = "manifest job count exceeds 16384";
                }
                else
                {
                    WfManifestJob* const job = &m->jobs[m->job_count];
                    memset(job, 0, sizeof(*job));
                    job->status = BUSTER_WF_MANIFEST_STATUS_UNSTARTED;
                    ok = wf_manifest_store_field(m, job, 4u, line + 4u, len - 4u, &failure);
                }
                if (ok)
                {
                    state = 1u;
                }
            }
            else
            {
                ok = false;
                failure = "text manifest expected a job line";
            }
        }
        else
        {
            const uint32_t field = state - 1u;
            const char* const prefix = state == 1u ? "src " : (state == 2u ? "obj " : (state == 3u ? "dep " : "target "));
            const uint32_t prefix_len = (uint32_t)strlen(prefix);
            WfManifestJob* const job = &m->jobs[m->job_count];
            if (len >= prefix_len && memcmp(line, prefix, prefix_len) == 0)
            {
                ok = wf_manifest_store_field(m, job, field, line + prefix_len, len - prefix_len, &failure);
            }
            else
            {
                ok = false;
                failure = "text manifest field is out of order or malformed";
            }
            if (ok)
            {
                state += 1u;
                if (state == 5u)
                {
                    m->job_count += 1u;
                    state = 0u;
                }
            }
        }
    }
    if (ok && (!header || m->job_count == 0u || state != 0u))
    {
        ok = false;
        failure = state != 0u ? "truncated text manifest record" : (m->job_count == 0u ? "manifest has no jobs" : "manifest has no header");
    }
    if (!ok)
    {
        *reason = failure;
    }
    return ok;
}

BUSTER_WF_COLD static bool wf_manifest_read(const WfCli* cli, WfManifest* m, const char** reason)
{
    bool ok = true;
    const char* path = cli->manifest_path;
    int fd = 0;
    bool close_fd = false;
    if (strcmp(path, "-") != 0)
    {
        fd = open(path, O_RDONLY | O_CLOEXEC);
        if (fd < 0)
        {
            ok = false;
            *reason = "cannot open manifest";
        }
        else
        {
            close_fd = true;
        }
    }
    if (ok)
    {
        struct stat st;
        const bool regular = fstat(fd, &st) == 0 && S_ISREG(st.st_mode);
        if (regular)
        {
            if (st.st_size < 0 || (uint64_t)st.st_size > BUSTER_WF_MANIFEST_MAX_BYTES)
            {
                ok = false;
                *reason = "manifest exceeds 16 MiB";
            }
            else if (st.st_size == 0)
            {
                ok = false;
                *reason = "manifest is empty";
            }
            else
            {
                void* const mapped = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
                if (mapped == MAP_FAILED)
                {
                    ok = false;
                    *reason = "cannot map manifest";
                }
                else
                {
                    m->raw = (uint8_t*)mapped;
                    m->raw_len = (uint64_t)st.st_size;
                    m->raw_map_len = (uint64_t)st.st_size;
                }
            }
        }
        else
        {
            const size_t cap = (size_t)BUSTER_WF_MANIFEST_MAX_BYTES + 1u;
            void* const mapped = mmap(NULL, cap, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
            if (mapped == MAP_FAILED)
            {
                ok = false;
                *reason = "cannot allocate manifest buffer";
            }
            else
            {
                m->raw = (uint8_t*)mapped;
                m->raw_map_len = cap;
                uint64_t used = 0u;
                while (ok)
                {
                    const size_t room = cap - (size_t)used;
                    const long got = wf_sys_read_raw(fd, m->raw + used, room);
                    if (got == -EINTR)
                    {
                        continue;
                    }
                    if (got < 0)
                    {
                        ok = false;
                        *reason = "cannot read manifest";
                    }
                    else if (got == 0)
                    {
                        break;
                    }
                    else
                    {
                        used += (uint64_t)got;
                        if (used > BUSTER_WF_MANIFEST_MAX_BYTES)
                        {
                            ok = false;
                            *reason = "manifest exceeds 16 MiB";
                        }
                    }
                }
                m->raw_len = used;
                if (ok && used == 0u)
                {
                    ok = false;
                    *reason = "manifest is empty";
                }
            }
        }
    }
    if (close_fd)
    {
        (void)close(fd);
    }
    return ok;
}

// Normalizes an output path to an absolute lexical path, rejecting a directory or dot-only final component.
BUSTER_WF_COLD static bool wf_manifest_normalize(const WfManifestCheck* check, const char* path, uint32_t path_len, char* out, uint32_t* out_len)
{
    bool ok = true;
    const uint32_t cap = BUSTER_WF_CLI_PATH_MAX;
    uint32_t last_slash = path_len;
    for (uint32_t i = path_len; i > 0u; i -= 1u)
    {
        if (path[i - 1u] == '/')
        {
            last_slash = i - 1u;
            break;
        }
    }
    const uint32_t base_start = last_slash == path_len ? 0u : last_slash + 1u;
    const uint32_t base_len = path_len - base_start;
    if (path_len == 0u || base_len == 0u ||
        (base_len == 1u && path[base_start] == '.') ||
        (base_len == 2u && path[base_start] == '.' && path[base_start + 1u] == '.'))
    {
        ok = false;
    }
    uint32_t n = 0u;
    if (ok)
    {
        if (path[0] == '/')
        {
            out[0] = '/';
            n = 1u;
        }
        else
        {
            if ((uint64_t)check->cwd_len + 1u > cap)
            {
                ok = false;
            }
            else
            {
                memcpy(out, check->cwd, check->cwd_len);
                n = check->cwd_len;
            }
        }
    }
    uint32_t i = 0u;
    while (ok && i < path_len)
    {
        while (i < path_len && path[i] == '/')
        {
            i += 1u;
        }
        if (i >= path_len)
        {
            break;
        }
        const uint32_t start = i;
        while (i < path_len && path[i] != '/')
        {
            i += 1u;
        }
        const uint32_t clen = i - start;
        if (clen == 1u && path[start] == '.')
        {
            continue;
        }
        if (clen == 2u && path[start] == '.' && path[start + 1u] == '.')
        {
            while (n > 1u && out[n - 1u] != '/')
            {
                n -= 1u;
            }
            if (n > 1u)
            {
                n -= 1u;
            }
        }
        else
        {
            if (n == 0u || out[n - 1u] != '/')
            {
                if (n + 1u >= cap)
                {
                    ok = false;
                    break;
                }
                out[n] = '/';
                n += 1u;
            }
            if ((uint64_t)n + clen >= cap)
            {
                ok = false;
                break;
            }
            memcpy(out + n, path + start, clen);
            n += clen;
        }
    }
    if (ok)
    {
        if (n == 0u)
        {
            n = 1u;
            out[0] = '/';
        }
        out[n] = '\0';
        *out_len = n;
    }
    return ok;
}

// Checks a destination (or registers a protected input path) against earlier entries, including lexical,
// directory and inode aliases. Inputs are allowed to repeat; destinations may not collide with anything.
BUSTER_WF_COLD static bool wf_manifest_check_add(WfManifestCheck* check, const char* path, uint32_t path_len, bool is_input, const char** reason)
{
    bool ok = true;
    bool already_known = false;
    char canon[BUSTER_WF_CLI_PATH_MAX];
    uint32_t canon_len = 0u;
    if (!wf_manifest_normalize(check, path, path_len, canon, &canon_len))
    {
        ok = false;
        *reason = is_input ? "invalid or overlong input path" : "invalid or overlong output destination";
    }
    const uint64_t canon_hash = ok ? wf_manifest_hash(canon, canon_len) : 0u;
    uint32_t canon_slot = ok ? (uint32_t)canon_hash & check->mask : 0u;
    if (ok)
    {
        while (check->canon_slots[canon_slot] != 0u)
        {
            const WfManifestDest* const d = &check->dests[check->canon_slots[canon_slot] - 1u];
            if (d->canon_hash == canon_hash && d->canon_len == canon_len && memcmp(d->canon, canon, canon_len) == 0)
            {
                already_known = true;
                if (!is_input)
                {
                    ok = false;
                    *reason = d->is_input ? "output destination collides with an input path" : "duplicate output destination";
                }
                break;
            }
            canon_slot = (canon_slot + 1u) & check->mask;
        }
    }
    struct stat st;
    const long error = ok && !already_known ? wf_sys_call3(SYS_stat, (long)path, (long)&st, 0) : -ENOENT;
    bool has_file = error == 0;
    if (wf_is_file_unknown(error))
    {
        ok = false;
        *reason = is_input ? "cannot tell which file an input path leads to" : "cannot tell which file an output destination leads to";
    }
    if (ok && !already_known && has_file && S_ISDIR(st.st_mode))
    {
        if (is_input)
        {
            has_file = false;
        }
        else
        {
            ok = false;
            *reason = "output destination is a directory";
        }
    }
    uint32_t slash = canon_len;
    while (ok && !already_known && slash > 0u && canon[slash - 1u] != '/')
    {
        slash -= 1u;
    }
    const char* const base = canon + slash;
    const uint32_t base_len = canon_len - slash;
    bool has_dir = false;
    uint64_t dir_dev = 0u;
    uint64_t dir_ino = 0u;
    uint64_t dir_hash = 0u;
    uint32_t dir_slot = 0u;
    uint32_t parent_slot = 0u;
    bool parent_hit = false;
    if (ok && !already_known)
    {
        const uint64_t parent_hash = wf_manifest_hash(canon, slash);
        parent_slot = (uint32_t)parent_hash & check->mask;
        while (!parent_hit && check->parent_slots[parent_slot] != 0u)
        {
            const WfManifestDest* const d = &check->dests[check->parent_slots[parent_slot] - 1u];
            if (d->parent_len == slash && memcmp(d->canon, canon, slash) == 0)
            {
                parent_hit = true;
                has_dir = d->has_dir;
                dir_dev = d->dir_dev;
                dir_ino = d->dir_ino;
            }
            else
            {
                parent_slot = (parent_slot + 1u) & check->mask;
            }
        }
    }
    if (ok && !already_known && !parent_hit)
    {
        char parent[BUSTER_WF_CLI_PATH_MAX];
        memcpy(parent, canon, slash);
        parent[slash] = '\0';
        const int dfd = open(parent, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        struct stat dst;
        has_dir = dfd >= 0 && fstat(dfd, &dst) == 0;
        if (dfd >= 0)
        {
            (void)close(dfd);
        }
        if (has_dir)
        {
            dir_dev = (uint64_t)dst.st_dev;
            dir_ino = (uint64_t)dst.st_ino;
            dir_hash = wf_manifest_mix(wf_manifest_hash(base, base_len) ^ dir_dev ^ (dir_ino * UINT64_C(0x9e3779b97f4a7c15)));
            dir_slot = (uint32_t)dir_hash & check->mask;
            while (ok && check->dir_slots[dir_slot] != 0u)
            {
                const WfManifestDest* const d = &check->dests[check->dir_slots[dir_slot] - 1u];
                if (d->has_dir && d->dir_hash == dir_hash && d->dir_dev == dir_dev && d->dir_ino == dir_ino &&
                    d->base_len == base_len && memcmp(d->base, base, base_len) == 0)
                {
                    if (is_input)
                    {
                        already_known = true;
                    }
                    else
                    {
                        ok = false;
                        *reason = d->is_input ? "output destination collides with an input path" : "duplicate output destination";
                    }
                    break;
                }
                dir_slot = (dir_slot + 1u) & check->mask;
            }
        }
    }
    uint64_t file_dev = 0u;
    uint64_t file_ino = 0u;
    uint64_t file_hash = 0u;
    uint32_t file_slot = 0u;
    if (ok && !already_known && has_file)
    {
        file_dev = (uint64_t)st.st_dev;
        file_ino = (uint64_t)st.st_ino;
        file_hash = wf_manifest_mix(file_dev ^ (file_ino * UINT64_C(0x9e3779b97f4a7c15)));
        file_slot = (uint32_t)file_hash & check->mask;
        while (ok && check->inode_slots[file_slot] != 0u)
        {
            const WfManifestDest* const d = &check->dests[check->inode_slots[file_slot] - 1u];
            if (d->has_file && d->file_dev == file_dev && d->file_ino == file_ino)
            {
                if (is_input)
                {
                    already_known = true;
                }
                else
                {
                    ok = false;
                    *reason = d->is_input ? "output destination collides with an input path" : "duplicate output destination";
                }
                break;
            }
            file_slot = (file_slot + 1u) & check->mask;
        }
    }
    if (ok && !already_known && check->canon_used + (uint64_t)canon_len + 1u > check->canon_cap)
    {
        ok = false;
        *reason = "manifest path storage exhausted";
    }
    if (ok && !already_known)
    {
        char* const stored = check->canon_pool + check->canon_used;
        memcpy(stored, canon, canon_len);
        stored[canon_len] = '\0';
        check->canon_used += (uint64_t)canon_len + 1u;
        WfManifestDest* const d = &check->dests[check->dest_count];
        d->canon = stored;
        d->canon_len = canon_len;
        d->canon_hash = canon_hash;
        d->base = stored + slash;
        d->base_len = base_len;
        d->parent_len = slash;
        d->has_dir = has_dir;
        d->dir_dev = dir_dev;
        d->dir_ino = dir_ino;
        d->dir_hash = dir_hash;
        d->has_file = has_file;
        d->file_dev = file_dev;
        d->file_ino = file_ino;
        d->is_input = is_input;
        check->canon_slots[canon_slot] = check->dest_count + 1u;
        if (has_dir && !parent_hit)
        {
            check->parent_slots[parent_slot] = check->dest_count + 1u;
            check->dir_slots[dir_slot] = check->dest_count + 1u;
        }
        if (has_file)
        {
            check->inode_slots[file_slot] = check->dest_count + 1u;
        }
        check->dest_count += 1u;
    }
    return ok;
}

BUSTER_WF_COLD static bool wf_manifest_validate(const WfCli* cli, const WfManifest* m, const char** reason)
{
    bool ok = true;
    char cwd[BUSTER_WF_CLI_PATH_MAX];
    const long cwd_raw = syscall(SYS_getcwd, cwd, (long)sizeof(cwd));
    if (cwd_raw <= 0 || (uint64_t)cwd_raw > sizeof(cwd))
    {
        ok = false;
        *reason = "cannot read the working directory";
    }
    const uint32_t cwd_len = ok ? (uint32_t)cwd_raw - 1u : 0u;
    const uint32_t max_dests = m->job_count * 3u + 2u;
    uint32_t table = 16u;
    while (table < max_dests * 4u)
    {
        table <<= 1u;
    }
    const uint64_t dest_bytes = (uint64_t)max_dests * sizeof(WfManifestDest);
    const uint64_t slots_bytes = (uint64_t)table * sizeof(uint32_t) * 4u;
    const uint64_t canon_cap = m->raw_len + ((uint64_t)cwd_len + 2u) * (uint64_t)max_dests + 1u;
    const uint64_t total = dest_bytes + slots_bytes + canon_cap;
    uint8_t* block = NULL;
    if (ok)
    {
        void* const mapped = mmap(NULL, (size_t)total, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
        if (mapped == MAP_FAILED)
        {
            ok = false;
            *reason = "cannot allocate manifest validation tables";
        }
        else
        {
            block = (uint8_t*)mapped;
        }
    }
    if (ok)
    {
        WfManifestCheck check;
        check.dests = (WfManifestDest*)block;
        check.canon_slots = (uint32_t*)(block + dest_bytes);
        check.parent_slots = (uint32_t*)(block + dest_bytes + (uint64_t)table * sizeof(uint32_t));
        check.dir_slots = (uint32_t*)(block + dest_bytes + (uint64_t)table * sizeof(uint32_t) * 2u);
        check.inode_slots = (uint32_t*)(block + dest_bytes + (uint64_t)table * sizeof(uint32_t) * 3u);
        check.mask = table - 1u;
        check.dest_count = 0u;
        check.max_dests = max_dests;
        check.canon_pool = (char*)(block + dest_bytes + slots_bytes);
        check.canon_cap = canon_cap;
        check.canon_used = 0u;
        check.cwd = cwd;
        check.cwd_len = cwd_len;
        if (strcmp(cli->manifest_path, "-") != 0)
        {
            ok = wf_manifest_check_add(&check, cli->manifest_path, (uint32_t)strlen(cli->manifest_path), true, reason);
        }
        for (uint32_t fi = 0u; ok && fi < m->job_count; fi += 1u)
        {
            const WfManifestJob* const job = &m->jobs[fi];
            ok = wf_manifest_check_add(&check, job->source, job->source_len, true, reason);
        }
        char derived[BUSTER_WF_CLI_PATH_MAX + 32u];
        for (uint32_t fi = 0u; ok && fi < m->job_count; fi += 1u)
        {
            const WfManifestJob* const job = &m->jobs[fi];
            ok = wf_manifest_check_add(&check, job->object, job->object_len, false, reason);
            const bool want_dep = cli->dep_write || job->dep_path_len != 0u || job->dep_target_len != 0u;
            if (ok && want_dep)
            {
                if (job->dep_path_len != 0u)
                {
                    ok = wf_manifest_check_add(&check, job->dep_path, job->dep_path_len, false, reason);
                }
                else
                {
                    wf_cli_dep_path_ex(cli, job->object, NULL, derived, (uint32_t)sizeof(derived));
                    ok = wf_manifest_check_add(&check, derived, (uint32_t)strlen(derived), false, reason);
                }
            }
        }
        if (ok && cli->manifest_report_path != NULL && strcmp(cli->manifest_report_path, "-") != 0)
        {
            ok = wf_manifest_check_add(&check, cli->manifest_report_path, (uint32_t)strlen(cli->manifest_report_path), false, reason);
        }
    }
    if (block != NULL)
    {
        (void)munmap(block, (size_t)total);
    }
    return ok;
}

BUSTER_WF_COLD static void wf_manifest_destroy(WfManifest* m)
{
    if (m->jobs_map != NULL && m->jobs_map_len != 0u)
    {
        (void)munmap(m->jobs_map, (size_t)m->jobs_map_len);
    }
    if (m->raw != NULL && m->raw_map_len != 0u)
    {
        (void)munmap(m->raw, (size_t)m->raw_map_len);
    }
    if (m->pool != NULL && m->pool_cap != 0u)
    {
        (void)munmap(m->pool, (size_t)m->pool_cap);
    }
    memset(m, 0, sizeof(*m));
}

// Reads, parses and validates the manifest named by cli->manifest_path. False leaves nothing for the caller to free.
BUSTER_WF_COLD static bool wf_manifest_load(const WfCli* cli, WfManifest* m)
{
    bool ok = false;
    const char* reason = NULL;
    memset(m, 0, sizeof(*m));
    if (wf_manifest_read(cli, m, &reason))
    {
        const uint64_t jobs_bytes = (uint64_t)BUSTER_WF_MANIFEST_MAX_JOBS * sizeof(WfManifestJob);
        const uint64_t pool_cap = m->raw_len + (uint64_t)BUSTER_WF_MANIFEST_MAX_JOBS * BUSTER_WF_MANIFEST_FIELDS + 1u;
        void* const jm = mmap(NULL, (size_t)jobs_bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
        void* const pm = mmap(NULL, (size_t)pool_cap, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
        if (jm == MAP_FAILED || pm == MAP_FAILED)
        {
            if (jm != MAP_FAILED)
            {
                (void)munmap(jm, (size_t)jobs_bytes);
            }
            if (pm != MAP_FAILED)
            {
                (void)munmap(pm, (size_t)pool_cap);
            }
            reason = "cannot allocate manifest storage";
        }
        else
        {
            m->jobs = (WfManifestJob*)jm;
            m->jobs_map = (uint8_t*)jm;
            m->jobs_map_len = jobs_bytes;
            m->pool = (uint8_t*)pm;
            m->pool_cap = pool_cap;
            bool parsed = false;
            if (m->raw_len >= BUSTER_WF_MANIFEST_MAGIC_LEN && memcmp(m->raw, BUSTER_WF_MANIFEST_MAGIC, BUSTER_WF_MANIFEST_MAGIC_LEN) == 0)
            {
                parsed = wf_manifest_parse_binary(m, &reason);
            }
            else
            {
                parsed = wf_manifest_parse_text(m, &reason);
            }
            ok = parsed && wf_manifest_validate(cli, m, &reason);
        }
    }
    if (!ok)
    {
        if (reason == NULL)
        {
            reason = "invalid manifest";
        }
        fprintf(stderr, "%s: manifest %s: %s\n", cli->tool, cli->manifest_path, reason);
        wf_manifest_destroy(m);
    }
    return ok;
}

BUSTER_WF_COLD static void wf_manifest_report_bytes(WfManifestReport* report, const void* data, uint32_t len)
{
    const uint8_t* bytes = (const uint8_t*)data;
    while (report->ok && len != 0u)
    {
        const uint32_t room = BUSTER_WF_MANIFEST_REPORT_BUFFER - report->used;
        const uint32_t take = len < room ? len : room;
        memcpy(report->buf + report->used, bytes, take);
        report->used += take;
        bytes += take;
        len -= take;
        if (report->used == BUSTER_WF_MANIFEST_REPORT_BUFFER)
        {
            uint32_t at = 0u;
            while (report->ok && at < report->used)
            {
                const long wrote = wf_sys_write_raw(report->fd, report->buf + at, (size_t)(report->used - at));
                if (wrote == -EINTR)
                {
                    continue;
                }
                if (wrote <= 0)
                {
                    report->ok = false;
                }
                else
                {
                    at += (uint32_t)wrote;
                }
            }
            report->used = 0u;
        }
    }
}

BUSTER_WF_COLD static void wf_manifest_report_u32(WfManifestReport* report, uint32_t value)
{
    uint8_t bytes[4];
    wf_manifest_put_u32(bytes, value);
    wf_manifest_report_bytes(report, bytes, 4u);
}

BUSTER_WF_COLD static bool wf_manifest_report_flush(WfManifestReport* report)
{
    uint32_t at = 0u;
    while (report->ok && at < report->used)
    {
        const long wrote = wf_sys_write_raw(report->fd, report->buf + at, (size_t)(report->used - at));
        if (wrote == -EINTR)
        {
            continue;
        }
        if (wrote <= 0)
        {
            report->ok = false;
        }
        else
        {
            at += (uint32_t)wrote;
        }
    }
    report->used = 0u;
    return report->ok;
}

// Compiles every manifest job in order, writes per-unit outputs and depfiles, and returns false on any failure.
// A failing unit loses its object and depfile; later units stay UNSTARTED.
BUSTER_WF_COLD static bool wf_manifest_run(WfEngine* eng, WfCli* cli, WfManifest* m)
{
    bool ok = true;
    const bool report_open = cli->manifest_report_path != NULL;
    int report_fd = -1;
    if (report_open)
    {
        if (strcmp(cli->manifest_report_path, "-") == 0)
        {
            report_fd = STDOUT_FILENO;
        }
        else
        {
            report_fd = open(cli->manifest_report_path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0666);
        }
        if (report_fd < 0)
        {
            fprintf(stderr, "%s: error: cannot open manifest report %s\n", cli->tool, cli->manifest_report_path);
            ok = false;
        }
    }
    if (ok)
    {
        for (uint32_t fi = 0u; fi < m->job_count; fi += 1u)
        {
            m->jobs[fi].status = BUSTER_WF_MANIFEST_STATUS_UNSTARTED;
            m->jobs[fi].diagnostic = NULL;
            m->jobs[fi].diagnostic_len = 0u;
        }
        bool all_ok = true;
        for (uint32_t fi = 0u; fi < m->job_count; fi += 1u)
        {
            WfManifestJob* const job = &m->jobs[fi];
            if (fi != 0u)
            {
                if (wf_pre_pool_active(eng))
                {
                    eng->deferred_warm_reset = true;
                }
                else
                {
                    wf_engine_reset_warm(eng);
                }
            }
            eng->batch_rem_plus1 = m->job_count - fi;
            const bool built = wf_compile_unit_pooled(eng, job->source, false);
            const bool want_dep = cli->dep_write || job->dep_path_len != 0u || job->dep_target_len != 0u;
            bool dep_ok = built;
            if (built && want_dep)
            {
                dep_ok = wf_cli_write_depfile_ex(cli, eng, job->source, job->object,
                                                 job->dep_path_len != 0u ? job->dep_path : NULL,
                                                 job->dep_target_len != 0u ? job->dep_target : NULL);
            }
            const bool wrote = dep_ok && wf_write_elf_file(eng, job->object);
            if (built && dep_ok && wrote)
            {
                wf_cli_publish_warnings(eng, job->source, job->request_id);
                job->status = BUSTER_WF_MANIFEST_STATUS_OK;
            }
            else
            {
                const char* const diagnostic = !built ? (eng->fail_reason != NULL ? eng->fail_reason : "compile failed")
                                                      : (!dep_ok ? "cannot write depfile"
                                                                 : (eng->fail_reason != NULL ? eng->fail_reason : "cannot write object file"));
                if (eng->elf_map != NULL)
                {
                    wf_elf_map_abort_cold(eng, true);
                }
                wf_cli_remove_output(cli, job->object);
                if (want_dep)
                {
                    char dep_buf[BUSTER_WF_CLI_PATH_MAX + 32u];
                    wf_cli_dep_path_ex(cli, job->object, job->dep_path_len != 0u ? job->dep_path : NULL,
                                       dep_buf, (uint32_t)sizeof(dep_buf));
                    wf_cli_unlink_regular(cli, dep_buf);
                }
                job->status = BUSTER_WF_MANIFEST_STATUS_FAILED;
                job->diagnostic = diagnostic;
                job->diagnostic_len = (uint32_t)strlen(diagnostic);
                wf_cli_publish_warnings(eng, job->source, job->request_id);
                wf_cli_report_failure(eng, job->source, diagnostic, job->request_id);
                all_ok = false;
                break;
            }
        }
        ok = all_ok;
        if (report_open)
        {
            WfManifestReport* const report = &wf_manifest_report_writer;
            report->fd = report_fd;
            report->used = 0u;
            report->ok = true;
            wf_manifest_report_bytes(report, BUSTER_WF_MANIFEST_REPORT_MAGIC, BUSTER_WF_MANIFEST_MAGIC_LEN);
            wf_manifest_report_u32(report, m->job_count);
            for (uint32_t fi = 0u; fi < m->job_count; fi += 1u)
            {
                const WfManifestJob* const job = &m->jobs[fi];
                const uint32_t diag_len = job->diagnostic_len;
                const uint32_t body_len = 4u + job->request_id_len + 4u + 4u + diag_len;
                wf_manifest_report_u32(report, body_len);
                wf_manifest_report_u32(report, job->request_id_len);
                wf_manifest_report_bytes(report, job->request_id, job->request_id_len);
                wf_manifest_report_u32(report, job->status);
                wf_manifest_report_u32(report, diag_len);
                if (diag_len != 0u)
                {
                    wf_manifest_report_bytes(report, job->diagnostic, diag_len);
                }
            }
            (void)wf_manifest_report_flush(report);
            if (report_fd != STDOUT_FILENO && close(report_fd) != 0)
            {
                report->ok = false;
            }
            if (!report->ok)
            {
                fprintf(stderr, "%s: error: cannot write manifest report %s\n", cli->tool, cli->manifest_report_path);
                ok = false;
            }
        }
    }
    return ok;
}
