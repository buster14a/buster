// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Immutable campaign inventory and complete-block evidence for #2036. This is administrative I/O, outside the
// timed commands. The runner hook owns the machine lock; this directory lock only serializes evidence writers.
// Every attempt is retained. Only a sealed, complete attempt can install a block's no-clobber completion record.
#define _GNU_SOURCE
#include <dirent.h>
#include <inttypes.h>
#include <limits.h>
#include <pthread.h>
#include <sched.h>
#include <sys/file.h>
#include <time.h>
#define main campaign_manifest_cli
#include "../performance/main.c"
#undef main
#include "campaign_process.h"

#define BUSTER_CAMPAIGN_ID_SIZE 97
#define BUSTER_CAMPAIGN_BLOCKS 256
#define BUSTER_CAMPAIGN_CASES 512
#define BUSTER_CAMPAIGN_TOTAL_CASES 4096
#define BUSTER_CAMPAIGN_INPUTS 8192
#define BUSTER_CAMPAIGN_HASH_WORKERS 16
#define BUSTER_CAMPAIGN_SECONDS 86400
#define BUSTER_CAMPAIGN_NS_PER_MS UINT64_C(1000000)
#define BUSTER_CAMPAIGN_NS_PER_SECOND UINT64_C(1000000000)

typedef struct CampaignInput CampaignInput;
struct CampaignInput
{
    char path[PATH_MAX];
    char digest[65];
};

typedef struct CampaignBlock CampaignBlock;
struct CampaignBlock
{
    char id[BUSTER_CAMPAIGN_ID_SIZE];
    uint64_t seconds;
    size_t case_count;
    char (*cases)[BUSTER_CAMPAIGN_ID_SIZE];
};

typedef struct Campaign Campaign;
struct Campaign
{
    PerfJson contract;
    char digest[65];
    char request[65];
    uint64_t seconds;
    CampaignInput* inputs;
    size_t input_count;
    CampaignBlock* blocks;
    size_t block_count;
    char directory[PATH_MAX];
    int descriptor;
};

typedef struct CampaignBegin CampaignBegin;
struct CampaignBegin
{
    char digest[65];
    char boot[64];
    uint64_t start_ns;
    uint64_t budget_ms;
};

typedef struct CampaignAccepted CampaignAccepted;
struct CampaignAccepted
{
    bool exists;
    char attempt[BUSTER_CAMPAIGN_ID_SIZE];
    char receipt[65];
    uint64_t elapsed_ms;
    size_t executed;
    size_t skipped;
};

static bool campaign_hex(const char* value, size_t length)
{
    bool valid = strlen(value) == length;
    bool nonzero = false;
    for (size_t i = 0; valid && i < length; i += 1)
    {
        valid = (value[i] >= '0' && value[i] <= '9') || (value[i] >= 'a' && value[i] <= 'f');
        nonzero = nonzero || value[i] != '0';
    }
    return valid && nonzero;
}

static bool campaign_id(const char* value)
{
    size_t length = strlen(value);
    bool valid = length > 0 && length < BUSTER_CAMPAIGN_ID_SIZE;
    for (size_t i = 0; valid && i < length; i += 1)
    {
        unsigned char c = (unsigned char)value[i];
        valid = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
    }
    return valid;
}

static bool campaign_string(const PerfJson* json, uint32_t node, char* output, size_t size)
{
    PerfBytes value = perf_json_text(json, node);
    bool valid = node < json->node_count && json->nodes[node].kind == PERF_JSON_STRING && value.size < size;
    for (size_t i = 0; valid && i < value.size; i += 1)
    {
        valid = value.data[i] >= 32 && value.data[i] != 127;
    }
    if (valid)
    {
        memcpy(output, value.data, value.size);
        output[value.size] = 0;
    }
    return valid;
}

static bool campaign_field(const PerfJson* json, uint32_t node, const char* field, char* output, size_t size)
{
    return campaign_string(json, perf_json_find(json, node, field), output, size);
}

static bool campaign_number(const PerfJson* json, uint32_t node, const char* field, uint64_t* value)
{
    uint32_t number = perf_json_find(json, node, field);
    bool valid = number < json->node_count && json->nodes[number].kind == PERF_JSON_NUMBER && perf_uint64(perf_json_text(json, number), value);
    return valid;
}

static bool campaign_boolean(const PerfJson* json, uint32_t node, const char* field, bool* value)
{
    uint32_t number = perf_json_find(json, node, field);
    bool valid = number < json->node_count && json->nodes[number].kind == PERF_JSON_BOOLEAN;
    if (valid)
    {
        *value = json->nodes[number].boolean;
    }
    return valid;
}

static bool campaign_now(clockid_t clock, uint64_t* value)
{
    struct timespec time = { 0 };
    bool valid = clock_gettime(clock, &time) == 0 && time.tv_sec >= 0;
    if (valid)
    {
        *value = (uint64_t)time.tv_sec * BUSTER_CAMPAIGN_NS_PER_SECOND + (uint64_t)time.tv_nsec;
    }
    return valid;
}

static bool campaign_boot(char value[64])
{
    FILE* file = fopen("/proc/sys/kernel/random/boot_id", "r");
    bool valid = file != NULL && fgets(value, 64, file) != NULL;
    if (file != NULL)
    {
        valid = fclose(file) == 0 && valid;
    }
    if (valid)
    {
        value[strcspn(value, "\n")] = 0;
        valid = strlen(value) == 36;
    }
    return valid;
}

static int campaign_directory(int parent, const char* name, bool create)
{
    bool created = create && mkdirat(parent, name, 0700) == 0;
    bool valid = !create || created || errno == EEXIST;
    valid = valid && (!created || parent == AT_FDCWD || fsync(parent) == 0);
    int descriptor = valid ? openat(parent, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC) : -1;
    return descriptor;
}

static bool campaign_exists(int directory, const char* name, bool* exists)
{
    struct stat information;
    int result = fstatat(directory, name, &information, AT_SYMLINK_NOFOLLOW);
    *exists = result == 0;
    return result == 0 || errno == ENOENT;
}

static bool campaign_read(int directory, const char* name, PerfBuffer* bytes)
{
    int descriptor = openat(directory, name, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
    struct stat before;
    bool valid = descriptor >= 0 && fstat(descriptor, &before) == 0 && S_ISREG(before.st_mode) && before.st_size >= 0 && before.st_size <= BUSTER_PERF_BYTE_LIMIT;
    bool done = false;
    while (valid && !done)
    {
        unsigned char block[65536];
        ssize_t size = read(descriptor, block, sizeof(block));
        if (size > 0)
        {
            valid = perf_buffer_append(bytes, (PerfBytes){ .data = block, .size = (size_t)size });
        }
        else if (size == 0)
        {
            done = true;
        }
        else
        {
            valid = errno == EINTR;
        }
    }
    struct stat after;
    valid = valid && fstat(descriptor, &after) == 0 && before.st_size == after.st_size && bytes->size == (size_t)after.st_size &&
        before.st_mtim.tv_sec == after.st_mtim.tv_sec && before.st_mtim.tv_nsec == after.st_mtim.tv_nsec &&
        before.st_ctim.tv_sec == after.st_ctim.tv_sec && before.st_ctim.tv_nsec == after.st_ctim.tv_nsec;
    if (descriptor >= 0)
    {
        valid = close(descriptor) == 0 && valid;
    }
    return valid;
}

static bool campaign_sync_file(const char* path)
{
    int descriptor = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
    struct stat information;
    bool valid = descriptor >= 0 && fstat(descriptor, &information) == 0 && S_ISREG(information.st_mode) && fsync(descriptor) == 0;
    if (descriptor >= 0)
    {
        valid = close(descriptor) == 0 && valid;
    }
    return valid;
}

// Compiler binaries can exceed the manifest reader's 64 MiB input budget. Hash them without materializing them.
static bool campaign_hash_file(int directory, const char* name, char digest[65], uint64_t* bytes)
{
    int descriptor = openat(directory, name, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
    struct stat before;
    bool valid = descriptor >= 0 && fstat(descriptor, &before) == 0 && S_ISREG(before.st_mode) && before.st_size >= 0;
    PerfSha256 hash = perf_sha256_start();
    uint64_t count = 0;
    bool done = false;
    while (valid && !done)
    {
        unsigned char block[65536];
        ssize_t size = read(descriptor, block, sizeof(block));
        if (size > 0)
        {
            count += (uint64_t)size;
            valid = perf_sha256_add(&hash, (PerfBytes){ .data = block, .size = (size_t)size });
        }
        else if (size == 0)
        {
            done = true;
        }
        else
        {
            valid = errno == EINTR;
        }
    }
    struct stat after;
    valid = valid && fstat(descriptor, &after) == 0 && before.st_size == after.st_size && count == (uint64_t)after.st_size &&
        before.st_mtim.tv_sec == after.st_mtim.tv_sec && before.st_mtim.tv_nsec == after.st_mtim.tv_nsec &&
        before.st_ctim.tv_sec == after.st_ctim.tv_sec && before.st_ctim.tv_nsec == after.st_ctim.tv_nsec;
    if (valid)
    {
        perf_sha256_finish(&hash, digest);
        *bytes = count;
    }
    if (descriptor >= 0)
    {
        valid = close(descriptor) == 0 && valid;
    }
    return valid;
}

// The inputs are hashed before and after every case, outside its measured command. A full campaign's 27 inputs hold
// about ten compiler binaries, so one file at a time spent about 6 s of each case's block budget (#2029). The files
// are independent: workers take the next unhashed one, and the slowest check is about its largest file's.
typedef struct CampaignHashWork CampaignHashWork;
struct CampaignHashWork
{
    const Campaign* campaign;
    bool* matches;
    size_t next;
};

static void* campaign_hash_worker(void* argument)
{
    CampaignHashWork* work = argument;
    size_t index = __atomic_fetch_add(&work->next, 1, __ATOMIC_RELAXED);
    while (index < work->campaign->input_count)
    {
        const CampaignInput* input = &work->campaign->inputs[index];
        char digest[65];
        uint64_t bytes = 0;
        work->matches[index] = campaign_hash_file(AT_FDCWD, input->path, digest, &bytes) && strcmp(digest, input->digest) == 0;
        index = __atomic_fetch_add(&work->next, 1, __ATOMIC_RELAXED);
    }
    return NULL;
}

static bool campaign_inputs(const Campaign* campaign)
{
    bool* matches = calloc(campaign->input_count, sizeof(*matches));
    bool valid = matches != NULL;
    if (valid)
    {
        CampaignHashWork work = {
            .campaign = campaign,
            .matches = matches,
            .next = 0
        };
        // The CPUs this process may run on, as a runner service's affinity or a cpuset limits them.
        cpu_set_t allowed;
        int count = sched_getaffinity(0, sizeof(allowed), &allowed) == 0 ? CPU_COUNT(&allowed) : 1;
        size_t workers = count > 1 ? (size_t)count : 1;
        workers = workers < BUSTER_CAMPAIGN_HASH_WORKERS ? workers : BUSTER_CAMPAIGN_HASH_WORKERS;
        workers = workers < campaign->input_count ? workers : campaign->input_count;
        // This thread is a worker too, so a thread that can't start only slows the check.
        pthread_t threads[BUSTER_CAMPAIGN_HASH_WORKERS];
        bool started[BUSTER_CAMPAIGN_HASH_WORKERS] = { 0 };
        for (size_t i = 1; i < workers; i += 1)
        {
            started[i] = pthread_create(&threads[i], NULL, campaign_hash_worker, &work) == 0;
        }
        campaign_hash_worker(&work);
        for (size_t i = 1; i < workers; i += 1)
        {
            if (started[i])
            {
                valid = pthread_join(threads[i], NULL) == 0 && valid;
            }
        }
        for (size_t i = 0; i < campaign->input_count; i += 1)
        {
            if (!matches[i])
            {
                fprintf(stderr, "campaign: prepared input changed or unavailable: %s\n", campaign->inputs[i].path);
                valid = false;
            }
        }
    }
    free(matches);
    return valid;
}

static bool campaign_write_all(int descriptor, PerfBytes bytes)
{
    bool valid = true;
    size_t position = 0;
    while (valid && position < bytes.size)
    {
        ssize_t written = write(descriptor, bytes.data + position, bytes.size - position);
        if (written > 0)
        {
            position += (size_t)written;
        }
        else
        {
            valid = written < 0 && errno == EINTR;
        }
    }
    return valid;
}

// A retry may discover identical bytes, but never replaces a prior receipt. The link makes publication atomic.
static bool campaign_publish(int directory, const char* name, PerfBytes bytes)
{
    static unsigned sequence;
    char temporary[80];
    snprintf(temporary, sizeof(temporary), ".staged-%ld-%u", (long)getpid(), sequence++);
    int descriptor = openat(directory, temporary, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    bool valid = descriptor >= 0 && campaign_write_all(descriptor, bytes) && fsync(descriptor) == 0;
    if (descriptor >= 0)
    {
        valid = close(descriptor) == 0 && valid;
    }
    if (valid && linkat(directory, temporary, directory, name, 0) != 0)
    {
        PerfBuffer previous = { 0 };
        valid = errno == EEXIST && campaign_read(directory, name, &previous) && perf_bytes_equal(bytes, perf_buffer_bytes(&previous));
        free(previous.data);
    }
    if (descriptor >= 0)
    {
        valid = unlinkat(directory, temporary, 0) == 0 && valid;
    }
    valid = valid && fsync(directory) == 0;
    return valid;
}

// Seals and payload publish in one atomic file, so a crash cannot leave a receipt visible without its digest.
static bool campaign_write_sealed(int directory, const char* name, PerfBytes payload, char digest[65])
{
    char local_digest[65];
    PerfJson json = { 0 };
    bool valid = perf_json_parse(&json, payload) && json.nodes[0].kind == PERF_JSON_OBJECT;
    PerfBytes record = { 0 };
    if (valid)
    {
        record.data = json.source.data + json.nodes[0].raw_offset;
        record.size = json.nodes[0].raw_size;
        valid = perf_sha256(record, local_digest);
    }
    PerfBuffer bytes = { 0 };
    valid = valid && perf_buffer_append(&bytes, perf_literal("{\"sha256\":\"")) && perf_buffer_append(&bytes, perf_literal(local_digest)) &&
        perf_buffer_append(&bytes, perf_literal("\",\"record\":")) && perf_buffer_append(&bytes, record) && perf_buffer_append(&bytes, perf_literal("}\n"));
    valid = valid && campaign_publish(directory, name, perf_buffer_bytes(&bytes));
    if (valid && digest != NULL)
    {
        memcpy(digest, local_digest, sizeof(local_digest));
    }
    free(bytes.data);
    perf_json_free(&json);
    return valid;
}

static bool campaign_read_sealed(int directory, const char* name, PerfJson* json, char digest[65])
{
    PerfBuffer bytes = { 0 };
    PerfJson envelope = { 0 };
    bool valid = campaign_read(directory, name, &bytes) && perf_json_parse(&envelope, perf_buffer_bytes(&bytes));
    uint32_t record = perf_json_find(&envelope, 0, "record");
    char expected[65];
    char actual[65];
    valid = valid && envelope.nodes[0].kind == PERF_JSON_OBJECT && envelope.nodes[0].children == 2 &&
        campaign_field(&envelope, 0, "sha256", expected, sizeof(expected)) && campaign_hex(expected, 64) &&
        record < envelope.node_count && envelope.nodes[record].kind == PERF_JSON_OBJECT;
    if (valid)
    {
        PerfJsonNode node = envelope.nodes[record];
        PerfBytes payload = { .data = envelope.source.data + node.raw_offset, .size = node.raw_size };
        valid = perf_sha256(payload, actual) && strcmp(actual, expected) == 0 && perf_json_parse(json, payload);
    }
    if (valid && digest != NULL)
    {
        memcpy(digest, actual, sizeof(actual));
    }
    free(bytes.data);
    perf_json_free(&envelope);
    return valid;
}

static bool campaign_json_string(FILE* file, const char* string)
{
    PerfBuffer bytes = { 0 };
    bool valid = perf_json_quote(&bytes, perf_literal(string)) && fwrite(bytes.data, 1, bytes.size, file) == bytes.size;
    free(bytes.data);
    return valid;
}

static bool campaign_save_stream(int directory, const char* name, FILE* file, char** text, size_t* length, char digest[65])
{
    bool valid = file != NULL;
    if (file != NULL)
    {
        valid = !ferror(file) && valid;
        valid = fclose(file) == 0 && valid;
    }
    valid = valid && campaign_write_sealed(directory, name, (PerfBytes){ .data = (unsigned char*)*text, .size = *length }, digest);
    free(*text);
    *text = NULL;
    return valid;
}

static bool campaign_identity(const Campaign* campaign, const CampaignBlock* block, const char* attempt, const PerfJson* json)
{
    uint64_t version = 0;
    bool valid = campaign_number(json, 0, "version", &version) && version == 1 &&
        perf_json_is(json, perf_json_find(json, 0, "campaign"), campaign->digest) &&
        perf_json_is(json, perf_json_find(json, 0, "block"), block->id) &&
        perf_json_is(json, perf_json_find(json, 0, "attempt"), attempt);
    return valid;
}

static bool campaign_load(const char* path, Campaign* campaign)
{
    PerfBuffer bytes = { 0 };
    bool valid = campaign_read(AT_FDCWD, path, &bytes) && perf_sha256(perf_buffer_bytes(&bytes), campaign->digest) &&
        perf_json_parse(&campaign->contract, perf_buffer_bytes(&bytes));
    free(bytes.data);
    const PerfJson* json = &campaign->contract;
    uint64_t version = 0;
    char identity[65];
    valid = valid && campaign_number(json, 0, "version", &version) && version == 1 &&
        campaign_field(json, 0, "request", campaign->request, sizeof(campaign->request)) && campaign_hex(campaign->request, 64) &&
        campaign_field(json, 0, "source", identity, sizeof(identity)) && campaign_hex(identity, 40) &&
        campaign_field(json, 0, "base", identity, sizeof(identity)) && (identity[0] == 0 || campaign_hex(identity, 40)) &&
        campaign_field(json, 0, "harness", identity, sizeof(identity)) && campaign_hex(identity, 64) &&
        campaign_field(json, 0, "corpus", identity, sizeof(identity)) && campaign_hex(identity, 64) &&
        campaign_field(json, 0, "config", identity, sizeof(identity)) && campaign_hex(identity, 64) &&
        campaign_number(json, 0, "campaign_seconds", &campaign->seconds) && campaign->seconds > 0 && campaign->seconds <= BUSTER_CAMPAIGN_SECONDS;
    uint32_t inputs = perf_json_find(json, 0, "inputs");
    campaign->input_count = perf_json_count(json, inputs);
    valid = valid && inputs < json->node_count && json->nodes[inputs].kind == PERF_JSON_ARRAY && campaign->input_count > 0 && campaign->input_count <= BUSTER_CAMPAIGN_INPUTS;
    campaign->inputs = valid ? calloc(campaign->input_count, sizeof(*campaign->inputs)) : NULL;
    valid = valid && campaign->inputs != NULL;
    size_t input_index = 0;
    for (uint32_t item = perf_json_first(json, inputs); valid && item != UINT32_MAX; item = perf_json_after(json, inputs, item))
    {
        CampaignInput* input = &campaign->inputs[input_index];
        valid = campaign_field(json, item, "path", input->path, sizeof(input->path)) && input->path[0] == '/' &&
            campaign_field(json, item, "sha256", input->digest, sizeof(input->digest)) && campaign_hex(input->digest, 64);
        for (size_t j = 0; valid && j < input_index; j += 1)
        {
            valid = strcmp(campaign->inputs[j].path, input->path) != 0;
        }
        input_index += 1;
    }
    uint32_t blocks = perf_json_find(json, 0, "blocks");
    campaign->block_count = perf_json_count(json, blocks);
    valid = valid && blocks < json->node_count && json->nodes[blocks].kind == PERF_JSON_ARRAY && campaign->block_count > 0 && campaign->block_count <= BUSTER_CAMPAIGN_BLOCKS;
    campaign->blocks = valid ? calloc(campaign->block_count, sizeof(*campaign->blocks)) : NULL;
    valid = valid && campaign->blocks != NULL;
    size_t block_index = 0;
    size_t total_cases = 0;
    for (uint32_t item = perf_json_first(json, blocks); valid && item != UINT32_MAX; item = perf_json_after(json, blocks, item))
    {
        CampaignBlock* block = &campaign->blocks[block_index];
        uint32_t cases = perf_json_find(json, item, "cases");
        block->case_count = perf_json_count(json, cases);
        valid = campaign_field(json, item, "id", block->id, sizeof(block->id)) && campaign_id(block->id) &&
            campaign_number(json, item, "seconds", &block->seconds) && block->seconds > 0 && block->seconds <= campaign->seconds &&
            cases < json->node_count && json->nodes[cases].kind == PERF_JSON_ARRAY && block->case_count > 0 && block->case_count <= BUSTER_CAMPAIGN_CASES;
        valid = valid && block->case_count <= BUSTER_CAMPAIGN_TOTAL_CASES - total_cases;
        total_cases += valid ? block->case_count : 0;
        block->cases = valid ? calloc(block->case_count, sizeof(*block->cases)) : NULL;
        valid = valid && block->cases != NULL;
        for (size_t previous = 0; valid && previous < block_index; previous += 1)
        {
            valid = strcmp(block->id, campaign->blocks[previous].id) != 0;
        }
        size_t case_index = 0;
        for (uint32_t entry = perf_json_first(json, cases); valid && entry != UINT32_MAX; entry = perf_json_after(json, cases, entry))
        {
            valid = campaign_string(json, entry, block->cases[case_index], BUSTER_CAMPAIGN_ID_SIZE) && campaign_id(block->cases[case_index]);
            for (size_t previous = 0; valid && previous <= block_index; previous += 1)
            {
                const CampaignBlock* older = &campaign->blocks[previous];
                size_t count = previous == block_index ? case_index : older->case_count;
                for (size_t c = 0; valid && c < count; c += 1)
                {
                    valid = strcmp(block->cases[case_index], older->cases[c]) != 0;
                }
            }
            case_index += 1;
        }
        block_index += 1;
    }
    return valid;
}

static bool campaign_bind(Campaign* campaign, const char* directory, bool create)
{
    campaign->descriptor = campaign_directory(AT_FDCWD, directory, create);
    bool valid = campaign->descriptor >= 0 && flock(campaign->descriptor, LOCK_EX) == 0 && realpath(directory, campaign->directory) != NULL;
    PerfBuffer existing = { 0 };
    if (valid && create)
    {
        valid = campaign_publish(campaign->descriptor, "contract.json", perf_buffer_bytes(&campaign->contract.source));
    }
    valid = valid && campaign_read(campaign->descriptor, "contract.json", &existing) &&
        perf_bytes_equal(perf_buffer_bytes(&existing), perf_buffer_bytes(&campaign->contract.source));
    free(existing.data);
    return valid;
}

static void campaign_free(Campaign* campaign)
{
    if (campaign->descriptor >= 0)
    {
        close(campaign->descriptor);
    }
    if (campaign->blocks != NULL)
    {
        for (size_t i = 0; i < campaign->block_count; i += 1)
        {
            free(campaign->blocks[i].cases);
        }
    }
    free(campaign->blocks);
    free(campaign->inputs);
    perf_json_free(&campaign->contract);
}

static CampaignBlock* campaign_find_block(const Campaign* campaign, const char* id)
{
    CampaignBlock* block = NULL;
    for (size_t i = 0; i < campaign->block_count; i += 1)
    {
        if (strcmp(campaign->blocks[i].id, id) == 0)
        {
            block = &campaign->blocks[i];
        }
    }
    return block;
}

static bool campaign_find_case(const CampaignBlock* block, const char* id)
{
    bool found = false;
    for (size_t i = 0; i < block->case_count; i += 1)
    {
        found = found || strcmp(block->cases[i], id) == 0;
    }
    return found;
}

static int campaign_block_directory(const Campaign* campaign, const CampaignBlock* block, bool create)
{
    int blocks = campaign_directory(campaign->descriptor, "blocks", create);
    int directory = blocks >= 0 ? campaign_directory(blocks, block->id, create) : -1;
    if (blocks >= 0)
    {
        close(blocks);
    }
    return directory;
}

static int campaign_attempt_directory(const Campaign* campaign, const CampaignBlock* block, const char* attempt, bool create)
{
    int directory = campaign_block_directory(campaign, block, create);
    int attempts = directory >= 0 ? campaign_directory(directory, "attempts", create) : -1;
    int result = attempts >= 0 ? campaign_directory(attempts, attempt, create) : -1;
    if (directory >= 0)
    {
        close(directory);
    }
    if (attempts >= 0)
    {
        close(attempts);
    }
    return result;
}

static bool campaign_attempt_path(const Campaign* campaign, const CampaignBlock* block, const char* attempt, char path[PATH_MAX])
{
    int length = snprintf(path, PATH_MAX, "%s/blocks/%s/attempts/%s", campaign->directory, block->id, attempt);
    return length > 0 && length < PATH_MAX;
}

static bool campaign_begin_read(const Campaign* campaign, const CampaignBlock* block, const char* attempt, int directory, CampaignBegin* begin)
{
    PerfJson json = { 0 };
    bool valid = campaign_read_sealed(directory, "begin.json", &json, begin->digest) && campaign_identity(campaign, block, attempt, &json) &&
        campaign_field(&json, 0, "boot", begin->boot, sizeof(begin->boot)) && strlen(begin->boot) == 36 &&
        campaign_number(&json, 0, "started_boottime_ns", &begin->start_ns) &&
        campaign_number(&json, 0, "budget_ms", &begin->budget_ms) && begin->budget_ms > 0 && begin->budget_ms <= block->seconds * 1000;
    perf_json_free(&json);
    return valid;
}

static bool campaign_case_seen(int directory, const char* id, bool* seen)
{
    const char* suffixes[] = { ".argv.json", ".log", ".result.json" };
    bool valid = true;
    *seen = false;
    for (size_t i = 0; valid && i < sizeof(suffixes) / sizeof(*suffixes); i += 1)
    {
        char name[128];
        snprintf(name, sizeof(name), "%s%s", id, suffixes[i]);
        bool exists = false;
        valid = campaign_exists(directory, name, &exists);
        *seen = *seen || exists;
    }
    return valid;
}

static bool campaign_step_read(const Campaign* campaign, const CampaignBlock* block, const char* attempt, int directory, const CampaignBegin* begin, const char* id, char digest[65], bool* successful)
{
    char name[128];
    snprintf(name, sizeof(name), "%s.result.json", id);
    PerfJson json = { 0 };
    bool valid = campaign_read_sealed(directory, name, &json, digest) && campaign_identity(campaign, block, attempt, &json) &&
        perf_json_is(&json, perf_json_find(&json, 0, "case"), id) &&
        perf_json_is(&json, perf_json_find(&json, 0, "begin_sha256"), begin->digest);
    char log_digest[65];
    char expected[65];
    uint64_t log_bytes = 0;
    uint64_t expected_bytes = 0;
    snprintf(name, sizeof(name), "%s.log", id);
    valid = valid && campaign_hash_file(directory, name, log_digest, &log_bytes) &&
        campaign_field(&json, 0, "log_sha256", expected, sizeof(expected)) && strcmp(expected, log_digest) == 0 &&
        campaign_number(&json, 0, "log_bytes", &expected_bytes) && log_bytes == expected_bytes;
    PerfJson arguments = { 0 };
    char arguments_digest[65];
    snprintf(name, sizeof(name), "%s.argv.json", id);
    valid = valid && campaign_read_sealed(directory, name, &arguments, arguments_digest) &&
        campaign_field(&json, 0, "argv_sha256", expected, sizeof(expected)) && strcmp(expected, arguments_digest) == 0;
    uint64_t status = 0;
    uint64_t start = 0;
    uint64_t end = 0;
    bool before = false;
    bool after = false;
    bool cleanup = false;
    bool timed_out = false;
    bool cancelled = false;
    bool descendants = false;
    valid = valid && campaign_number(&json, 0, "status", &status) && status <= 255 &&
        campaign_number(&json, 0, "started_boottime_ns", &start) && campaign_number(&json, 0, "finished_boottime_ns", &end) && end >= start && start >= begin->start_ns &&
        campaign_boolean(&json, 0, "inputs_before", &before) && campaign_boolean(&json, 0, "inputs_after", &after) &&
        campaign_boolean(&json, 0, "cleanup", &cleanup) && campaign_boolean(&json, 0, "timed_out", &timed_out) &&
        campaign_boolean(&json, 0, "cancelled", &cancelled) && campaign_boolean(&json, 0, "descendants", &descendants);
    *successful = valid && status == 0 && before && after && cleanup && !timed_out && !cancelled && !descendants && end - begin->start_ns <= begin->budget_ms * BUSTER_CAMPAIGN_NS_PER_MS;
    perf_json_free(&arguments);
    perf_json_free(&json);
    return valid;
}

static bool campaign_receipt_read(const Campaign* campaign, const CampaignBlock* block, const char* attempt, int directory, CampaignAccepted* accepted, bool require_complete)
{
    PerfJson json = { 0 };
    CampaignBegin begin = { 0 };
    bool valid = campaign_begin_read(campaign, block, attempt, directory, &begin) &&
        campaign_read_sealed(directory, "result.json", &json, accepted->receipt) && campaign_identity(campaign, block, attempt, &json) &&
        perf_json_is(&json, perf_json_find(&json, 0, "begin_sha256"), begin.digest) &&
        campaign_number(&json, 0, "elapsed_ms", &accepted->elapsed_ms);
    PerfJson outcomes = { 0 };
    char outcomes_digest[65];
    valid = valid && campaign_read_sealed(directory, "outcomes.json", &outcomes, outcomes_digest) &&
        perf_json_is(&json, perf_json_find(&json, 0, "outcomes_sha256"), outcomes_digest);
    bool complete = perf_json_is(&json, perf_json_find(&json, 0, "status"), "complete");
    valid = valid && (complete || perf_json_is(&json, perf_json_find(&json, 0, "status"), "incomplete")) && (!require_complete || complete);
    uint32_t cases = perf_json_find(&json, 0, "cases");
    valid = valid && cases < json.node_count && json.nodes[cases].kind == PERF_JSON_ARRAY && perf_json_count(&json, cases) == block->case_count;
    size_t index = 0;
    for (uint32_t item = perf_json_first(&json, cases); valid && item != UINT32_MAX; item = perf_json_after(&json, cases, item))
    {
        const char* id = block->cases[index];
        uint32_t outcome = perf_json_find(&outcomes, 0, id);
        valid = perf_json_is(&json, perf_json_find(&json, item, "id"), id);
        bool skipped = perf_json_is(&json, perf_json_find(&json, item, "outcome"), "skipped");
        bool succeeded = perf_json_is(&json, perf_json_find(&json, item, "outcome"), "success");
        if (complete && skipped)
        {
            bool seen = false;
            valid = valid && perf_json_is(&outcomes, perf_json_find(&outcomes, outcome, "outcome"), "skipped") &&
                perf_json_is(&outcomes, perf_json_find(&outcomes, outcome, "conclusion"), "skipped") &&
                campaign_case_seen(directory, id, &seen) && !seen;
            accepted->skipped += 1;
        }
        else if (complete && succeeded)
        {
            char step_digest[65];
            bool successful = false;
            valid = valid && perf_json_is(&outcomes, perf_json_find(&outcomes, outcome, "outcome"), "success") &&
                perf_json_is(&outcomes, perf_json_find(&outcomes, outcome, "conclusion"), "success") &&
                campaign_step_read(campaign, block, attempt, directory, &begin, id, step_digest, &successful) && successful &&
                perf_json_is(&json, perf_json_find(&json, item, "receipt_sha256"), step_digest);
            accepted->executed += 1;
        }
        else if (complete)
        {
            valid = false;
        }
        index += 1;
    }
    valid = valid && (!complete || accepted->elapsed_ms <= begin.budget_ms);
    perf_json_free(&outcomes);
    perf_json_free(&json);
    return valid;
}

static bool campaign_accepted(const Campaign* campaign, const CampaignBlock* block, CampaignAccepted* accepted)
{
    int directory = campaign_block_directory(campaign, block, false);
    bool valid = directory >= 0 || errno == ENOENT;
    if (valid && directory >= 0)
    {
        valid = campaign_exists(directory, "complete.json", &accepted->exists);
        if (valid && accepted->exists)
        {
            PerfJson json = { 0 };
            char expected[65];
            valid = campaign_read_sealed(directory, "complete.json", &json, NULL) &&
                campaign_field(&json, 0, "attempt", accepted->attempt, sizeof(accepted->attempt)) && campaign_id(accepted->attempt) &&
                campaign_identity(campaign, block, accepted->attempt, &json) &&
                campaign_field(&json, 0, "receipt_sha256", expected, sizeof(expected)) && campaign_hex(expected, 64);
            int attempt = valid ? campaign_attempt_directory(campaign, block, accepted->attempt, false) : -1;
            valid = valid && attempt >= 0 && campaign_receipt_read(campaign, block, accepted->attempt, attempt, accepted, true) && strcmp(expected, accepted->receipt) == 0;
            if (attempt >= 0)
            {
                close(attempt);
            }
            perf_json_free(&json);
        }
    }
    if (directory >= 0)
    {
        close(directory);
    }
    return valid;
}

// Completed attempts charge their actual occupation, including input checks. A crashed attempt reserves its
// entire block budget: a missing final receipt never lets retries acquire an unbounded total measurement budget.
static bool campaign_spent(const Campaign* campaign, uint64_t* milliseconds, size_t* attempts_per_block)
{
    bool valid = true;
    *milliseconds = 0;
    size_t attempt_count = 0;
    for (size_t i = 0; valid && i < campaign->block_count; i += 1)
    {
        const CampaignBlock* block = &campaign->blocks[i];
        int directory = campaign_block_directory(campaign, block, false);
        valid = directory >= 0 || errno == ENOENT;
        int attempts = directory >= 0 ? campaign_directory(directory, "attempts", false) : -1;
        valid = valid && (directory < 0 || attempts >= 0 || errno == ENOENT);
        DIR* entries = attempts >= 0 ? fdopendir(attempts) : NULL;
        valid = valid && (attempts < 0 || entries != NULL);
        bool done = entries == NULL;
        while (valid && !done)
        {
            errno = 0;
            struct dirent* entry = readdir(entries);
            if (entry == NULL)
            {
                done = true;
                valid = errno == 0;
            }
            else if (strcmp(entry->d_name, ".") != 0 && strcmp(entry->d_name, "..") != 0)
            {
                valid = campaign_id(entry->d_name) && attempt_count < 10000;
                int attempt = valid ? campaign_directory(attempts, entry->d_name, false) : -1;
                valid = valid && attempt >= 0;
                uint64_t charge = block->seconds * 1000;
                CampaignBegin begin = { 0 };
                bool started = false;
                valid = valid && campaign_exists(attempt, "begin.json", &started);
                if (valid && started)
                {
                    valid = campaign_begin_read(campaign, block, entry->d_name, attempt, &begin);
                    charge = begin.budget_ms;
                    bool finished = false;
                    valid = valid && campaign_exists(attempt, "result.json", &finished);
                    if (valid && finished)
                    {
                        CampaignAccepted receipt = { 0 };
                        valid = campaign_receipt_read(campaign, block, entry->d_name, attempt, &receipt, false);
                        charge = receipt.elapsed_ms;
                    }
                }
                valid = valid && charge <= UINT64_MAX - *milliseconds;
                if (valid)
                {
                    *milliseconds += charge;
                    attempt_count += 1;
                    if (attempts_per_block != NULL)
                    {
                        attempts_per_block[i] += 1;
                    }
                }
                if (attempt >= 0)
                {
                    close(attempt);
                }
            }
        }
        if (entries != NULL)
        {
            closedir(entries);
        }
        else if (attempts >= 0)
        {
            close(attempts);
        }
        if (directory >= 0)
        {
            close(directory);
        }
    }
    return valid;
}

static bool campaign_begin(Campaign* campaign, CampaignBlock* block, const char* attempt)
{
    CampaignAccepted accepted = { 0 };
    uint64_t realtime = 0;
    uint64_t boottime = 0;
    bool valid = campaign_now(CLOCK_REALTIME, &realtime) && campaign_now(CLOCK_BOOTTIME, &boottime) &&
        campaign_accepted(campaign, block, &accepted) && campaign_inputs(campaign);
    char path[PATH_MAX];
    valid = valid && campaign_attempt_path(campaign, block, accepted.exists ? accepted.attempt : attempt, path);
    if (valid && accepted.exists)
    {
        printf("run=false\nattempt_directory=%s\ncampaign=%s\n", path, campaign->digest);
    }
    else if (valid)
    {
        uint64_t spent = 0;
        valid = campaign_spent(campaign, &spent, NULL) && spent < campaign->seconds * 1000;
        uint64_t remaining = valid ? campaign->seconds * 1000 - spent : 0;
        uint64_t budget = remaining < block->seconds * 1000 ? remaining : block->seconds * 1000;
        int directory = valid ? campaign_attempt_directory(campaign, block, attempt, true) : -1;
        bool exists = false;
        valid = valid && directory >= 0 && campaign_exists(directory, "begin.json", &exists) && !exists;
        char boot[64];
        valid = valid && campaign_boot(boot);
        if (valid)
        {
            char* text = NULL;
            size_t length = 0;
            FILE* file = open_memstream(&text, &length);
            if (file != NULL)
            {
                fprintf(file, "{\"version\":1,\"campaign\":\"%s\",\"block\":\"%s\",\"attempt\":\"%s\",\"boot\":\"%s\",\"started_at_ns\":%" PRIu64 ",\"started_boottime_ns\":%" PRIu64 ",\"budget_ms\":%" PRIu64 "}",
                    campaign->digest, block->id, attempt, boot, realtime, boottime, budget);
            }
            valid = campaign_save_stream(directory, "begin.json", file, &text, &length, NULL);
        }
        if (directory >= 0)
        {
            close(directory);
        }
        if (valid)
        {
            printf("run=true\nattempt_directory=%s\ncampaign=%s\nblock_budget_ms=%" PRIu64 "\n", path, campaign->digest, budget);
        }
        else
        {
            fprintf(stderr, "campaign: block cannot begin; invalid state, reused attempt, changed inputs or campaign budget exhausted\n");
        }
    }
    return valid;
}

static bool campaign_arguments(int directory, const char* id, char** arguments, char digest[65])
{
    char name[128];
    snprintf(name, sizeof(name), "%s.argv.json", id);
    char* text = NULL;
    size_t length = 0;
    FILE* file = open_memstream(&text, &length);
    bool valid = file != NULL;
    if (file != NULL)
    {
        fputs("{\"argv\":[", file);
        for (size_t i = 0; valid && arguments[i] != NULL; i += 1)
        {
            if (i != 0)
            {
                fputc(',', file);
            }
            valid = campaign_json_string(file, arguments[i]);
        }
        fputs("]}", file);
    }
    if (!valid && file != NULL)
    {
        fclose(file);
        file = NULL;
    }
    valid = campaign_save_stream(directory, name, file, &text, &length, digest) && valid;
    return valid;
}

static int campaign_step(Campaign* campaign, CampaignBlock* block, const char* attempt, const char* id, char** arguments)
{
    CampaignAccepted accepted = { 0 };
    bool valid = campaign_find_case(block, id) && campaign_accepted(campaign, block, &accepted) && !accepted.exists;
    int directory = valid ? campaign_attempt_directory(campaign, block, attempt, false) : -1;
    CampaignBegin begin = { 0 };
    bool seen = false;
    bool finished = false;
    char boot[64];
    valid = valid && directory >= 0 && campaign_begin_read(campaign, block, attempt, directory, &begin) &&
        campaign_boot(boot) && strcmp(boot, begin.boot) == 0 && campaign_case_seen(directory, id, &seen) && !seen &&
        campaign_exists(directory, "result.json", &finished) && !finished;
    char arguments_digest[65];
    uint64_t start = 0;
    valid = valid && campaign_now(CLOCK_BOOTTIME, &start) && start >= begin.start_ns &&
        campaign_arguments(directory, id, arguments, arguments_digest);
    bool before = valid && campaign_inputs(campaign);
    uint64_t now = 0;
    valid = valid && campaign_now(CLOCK_BOOTTIME, &now) && now >= begin.start_ns;
    uint64_t elapsed = valid ? (now - begin.start_ns) / BUSTER_CAMPAIGN_NS_PER_MS : 0;
    uint64_t remaining = valid && elapsed < begin.budget_ms ? begin.budget_ms - elapsed : 0;
    char path[PATH_MAX];
    char log_path[PATH_MAX];
    valid = valid && campaign_attempt_path(campaign, block, attempt, path);
    int path_length = valid ? snprintf(log_path, sizeof(log_path), "%s/%s.log", path, id) : -1;
    valid = valid && path_length > 0 && (size_t)path_length < sizeof(log_path);
    CampaignProcessResult result = {
        .status = 125,
        .cleanup = true
    };
    if (valid && before && remaining > 0)
    {
        result = campaign_process_run(arguments, log_path, remaining);
    }
    else if (valid)
    {
        char name[128];
        snprintf(name, sizeof(name), "%s.log", id);
        valid = campaign_publish(directory, name, perf_literal("campaign: inputs invalid or block budget exhausted before command\n"));
        result.timed_out = remaining == 0;
        result.status = result.timed_out ? 124 : 125;
    }
    bool after = valid && before && campaign_inputs(campaign);
    char log_digest[65];
    uint64_t log_bytes = 0;
    valid = valid && campaign_sync_file(log_path) && campaign_hash_file(AT_FDCWD, log_path, log_digest, &log_bytes);
    uint64_t end = 0;
    valid = valid && campaign_now(CLOCK_BOOTTIME, &end) && end >= start;
    if (valid && (!after || end - begin.start_ns > begin.budget_ms * BUSTER_CAMPAIGN_NS_PER_MS) && result.status == 0)
    {
        result.status = after ? 124 : 125;
        result.timed_out = after;
    }
    if (valid)
    {
        char name[128];
        snprintf(name, sizeof(name), "%s.result.json", id);
        char* text = NULL;
        size_t length = 0;
        FILE* file = open_memstream(&text, &length);
        if (file != NULL)
        {
            fprintf(file, "{\"version\":1,\"campaign\":\"%s\",\"block\":\"%s\",\"attempt\":\"%s\",\"case\":\"%s\",\"begin_sha256\":\"%s\",\"argv_sha256\":\"%s\",\"log_sha256\":\"%s\",\"log_bytes\":%" PRIu64 ",\"started_boottime_ns\":%" PRIu64 ",\"finished_boottime_ns\":%" PRIu64 ",\"process_elapsed_ns\":%" PRIu64 ",\"status\":%d,\"inputs_before\":%s,\"inputs_after\":%s,\"timed_out\":%s,\"cancelled\":%s,\"descendants\":%s,\"cleanup\":%s}",
                campaign->digest, block->id, attempt, id, begin.digest, arguments_digest, log_digest, log_bytes, start, end, result.elapsed_ns, result.status,
                before ? "true" : "false", after ? "true" : "false", result.timed_out ? "true" : "false", result.cancelled ? "true" : "false", result.descendants ? "true" : "false", result.cleanup ? "true" : "false");
        }
        valid = campaign_save_stream(directory, name, file, &text, &length, NULL);
    }
    if (valid)
    {
        // Keep the GitHub step's useful output as well as the sealed raw file. Printing follows measurement.
        int log = open(log_path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
        bool copied = log >= 0;
        bool done = false;
        while (copied && !done)
        {
            unsigned char bytes[65536];
            ssize_t count = read(log, bytes, sizeof(bytes));
            if (count > 0)
            {
                copied = campaign_write_all(STDOUT_FILENO, (PerfBytes){ .data = bytes, .size = (size_t)count });
            }
            else if (count == 0)
            {
                done = true;
            }
            else
            {
                copied = errno == EINTR;
            }
        }
        if (log >= 0)
        {
            close(log);
        }
        valid = valid && copied;
    }
    if (directory >= 0)
    {
        close(directory);
    }
    if (!valid)
    {
        fprintf(stderr, "campaign: step cannot run or seal evidence (invalid state, identity or repeated case)\n");
    }
    else if (result.descendants)
    {
        fprintf(stderr, "campaign: case %s left descendants for the supervisor to reap; evidence is incomplete\n", id);
    }
    return valid ? result.status : 125;
}

static bool campaign_finish(Campaign* campaign, CampaignBlock* block, const char* attempt, const char* outcomes_path)
{
    CampaignAccepted accepted = { 0 };
    bool valid = campaign_accepted(campaign, block, &accepted);
    bool complete = valid && accepted.exists;
    if (valid && accepted.exists)
    {
        printf("complete=true\naccepted=true\nattempt=%s\n", accepted.attempt);
    }
    else if (valid)
    {
        int directory = campaign_attempt_directory(campaign, block, attempt, false);
        CampaignBegin begin = { 0 };
        PerfBuffer outcomes_bytes = { 0 };
        PerfJson outcomes = { 0 };
        valid = directory >= 0 && campaign_begin_read(campaign, block, attempt, directory, &begin) &&
            campaign_read(AT_FDCWD, outcomes_path, &outcomes_bytes) && perf_json_parse(&outcomes, perf_buffer_bytes(&outcomes_bytes)) && outcomes.nodes[0].kind == PERF_JSON_OBJECT;
        char outcomes_digest[65];
        valid = valid && campaign_write_sealed(directory, "outcomes.json", perf_buffer_bytes(&outcomes_bytes), outcomes_digest);
        bool finished = false;
        valid = valid && campaign_exists(directory, "result.json", &finished);
        if (valid && finished)
        {
            CampaignAccepted previous = { 0 };
            valid = campaign_receipt_read(campaign, block, attempt, directory, &previous, false);
            PerfJson receipt = { 0 };
            valid = valid && campaign_read_sealed(directory, "result.json", &receipt, NULL);
            complete = valid && perf_json_is(&receipt, perf_json_find(&receipt, 0, "status"), "complete");
            perf_json_free(&receipt);
        }
        else if (valid)
        {
            uint64_t end = 0;
            char boot[64];
            bool same_boot = campaign_boot(boot) && strcmp(boot, begin.boot) == 0;
            bool clock_valid = campaign_now(CLOCK_BOOTTIME, &end) && end >= begin.start_ns;
            complete = same_boot && clock_valid && campaign_inputs(campaign);
            char* text = NULL;
            size_t length = 0;
            FILE* file = open_memstream(&text, &length);
            valid = file != NULL;
            if (file != NULL)
            {
                fprintf(file, "{\"version\":1,\"campaign\":\"%s\",\"block\":\"%s\",\"attempt\":\"%s\",\"begin_sha256\":\"%s\",\"outcomes_sha256\":\"%s\",\"cases\":[",
                    campaign->digest, block->id, attempt, begin.digest, outcomes_digest);
                for (size_t i = 0; i < block->case_count; i += 1)
                {
                    const char* id = block->cases[i];
                    uint32_t outcome = perf_json_find(&outcomes, 0, id);
                    bool skipped = perf_json_is(&outcomes, perf_json_find(&outcomes, outcome, "outcome"), "skipped") &&
                        perf_json_is(&outcomes, perf_json_find(&outcomes, outcome, "conclusion"), "skipped");
                    bool success = perf_json_is(&outcomes, perf_json_find(&outcomes, outcome, "outcome"), "success") &&
                        perf_json_is(&outcomes, perf_json_find(&outcomes, outcome, "conclusion"), "success");
                    bool seen = false;
                    bool seen_valid = campaign_case_seen(directory, id, &seen);
                    char step_digest[65] = "";
                    bool successful = false;
                    bool receipt_valid = !seen || campaign_step_read(campaign, block, attempt, directory, &begin, id, step_digest, &successful);
                    bool case_complete = seen_valid && ((skipped && !seen) || (success && seen && receipt_valid && successful));
                    complete = complete && case_complete;
                    fprintf(file, "%s{\"id\":\"%s\",\"outcome\":\"%s\",\"receipt_sha256\":\"%s\"}", i == 0 ? "" : ",", id, skipped ? "skipped" : success ? "success" : "incomplete", step_digest);
                }
                clock_valid = campaign_now(CLOCK_BOOTTIME, &end) && end >= begin.start_ns;
                uint64_t elapsed = same_boot && clock_valid ? (end - begin.start_ns + BUSTER_CAMPAIGN_NS_PER_MS - 1) / BUSTER_CAMPAIGN_NS_PER_MS : begin.budget_ms;
                complete = complete && clock_valid && elapsed <= begin.budget_ms;
                fprintf(file, "],\"elapsed_ms\":%" PRIu64 ",\"status\":\"%s\"}", elapsed, complete ? "complete" : "incomplete");
            }
            valid = campaign_save_stream(directory, "result.json", file, &text, &length, NULL) && valid;
        }
        if (valid && complete)
        {
            CampaignAccepted receipt = { 0 };
            valid = campaign_receipt_read(campaign, block, attempt, directory, &receipt, true);
            int block_directory = valid ? campaign_block_directory(campaign, block, false) : -1;
            valid = valid && block_directory >= 0;
            if (valid)
            {
                char* text = NULL;
                size_t length = 0;
                FILE* file = open_memstream(&text, &length);
                if (file != NULL)
                {
                    fprintf(file, "{\"version\":1,\"campaign\":\"%s\",\"block\":\"%s\",\"attempt\":\"%s\",\"receipt_sha256\":\"%s\"}", campaign->digest, block->id, attempt, receipt.receipt);
                }
                valid = campaign_save_stream(block_directory, "complete.json", file, &text, &length, NULL);
            }
            if (block_directory >= 0)
            {
                close(block_directory);
            }
        }
        free(outcomes_bytes.data);
        perf_json_free(&outcomes);
        if (directory >= 0)
        {
            close(directory);
        }
        if (valid)
        {
            printf("complete=%s\naccepted=%s\nattempt=%s\n", complete ? "true" : "false", complete ? "true" : "false", attempt);
        }
    }
    if (!valid || !complete)
    {
        fprintf(stderr, "campaign: block incomplete; retained attempts cannot supply a passing comparison\n");
    }
    return valid && complete;
}

static bool campaign_report(Campaign* campaign)
{
    CampaignAccepted* blocks = calloc(campaign->block_count, sizeof(*blocks));
    size_t* attempts = calloc(campaign->block_count, sizeof(*attempts));
    bool valid = blocks != NULL && attempts != NULL;
    uint64_t spent = 0;
    valid = valid && campaign_spent(campaign, &spent, attempts);
    size_t complete = 0;
    for (size_t i = 0; valid && i < campaign->block_count; i += 1)
    {
        valid = campaign_accepted(campaign, &campaign->blocks[i], &blocks[i]);
        complete += valid && blocks[i].exists;
    }
    bool bounded = valid && spent <= campaign->seconds * 1000;
    bool passed = valid && bounded && complete == campaign->block_count;
    printf("{\"version\":1,\"campaign\":\"%s\",\"request\":\"%s\",\"status\":\"%s\",\"complete\":%s,\"completed_blocks\":%zu,\"required_blocks\":%zu,\"charged_ms\":%" PRIu64 ",\"campaign_limit_ms\":%" PRIu64 ",\"blocks\":[",
        campaign->digest, campaign->request, !valid ? "invalid" : passed ? "complete" : "incomplete", passed ? "true" : "false", complete, campaign->block_count, spent, campaign->seconds * 1000);
    for (size_t i = 0; blocks != NULL && attempts != NULL && i < campaign->block_count; i += 1)
    {
        printf("%s{\"id\":\"%s\",\"status\":\"%s\",\"attempt\":\"%s\",\"receipt_sha256\":\"%s\",\"attempt_count\":%zu,\"elapsed_ms\":%" PRIu64 ",\"executed_cases\":%zu,\"skipped_cases\":%zu}",
            i == 0 ? "" : ",", campaign->blocks[i].id, !valid ? "unverified" : blocks[i].exists ? "complete" : "missing", blocks[i].attempt, blocks[i].receipt, attempts[i], blocks[i].elapsed_ms, blocks[i].executed, blocks[i].skipped);
    }
    printf("],\"limitations\":[\"Complete execution coverage does not itself establish a performance verdict\",\"Interrupted attempts conservatively consume their reserved block budget\",\"Resumed blocks require fresh controls in their pinned measurement recipe\"]}\n");
    free(attempts);
    free(blocks);
    return passed && !ferror(stdout);
}

// The invoking job must remain alive while this process reads or hashes inputs too. Arming this only inside
// campaign_process_run would let a parent die during preparation and leave an orphan that later starts work.
// The live-child supervisor temporarily replaces this default action to reap descendants before terminating.
static bool campaign_owner(void)
{
    const pid_t owner = getppid();
    struct sigaction action = {
        .sa_handler = SIG_DFL
    };
    struct sigaction parent = {
        .sa_handler = campaign_process_parent_exited
    };
    sigemptyset(&action.sa_mask);
    sigemptyset(&parent.sa_mask);
    sigset_t unblocked;
    sigemptyset(&unblocked);
    sigaddset(&unblocked, SIGTERM);
    sigaddset(&unblocked, SIGUSR1);
    bool valid = sigaction(SIGTERM, &action, NULL) == 0 && sigaction(SIGUSR1, &parent, NULL) == 0 &&
        campaign_process_watch_parent(owner) && sigprocmask(SIG_UNBLOCK, &unblocked, NULL) == 0;
    if (!valid)
    {
        fprintf(stderr, "campaign: invoking job unavailable; refusing orphaned work\n");
    }
    return valid;
}

int main(int argc, char** argv)
{
    bool owned = campaign_owner();
    Campaign campaign = { .descriptor = -1 };
    bool valid = owned && argc >= 4 && campaign_load(argv[2], &campaign);
    int result = 2;
    if (valid)
    {
        bool initialize = strcmp(argv[1], "init") == 0;
        valid = campaign_bind(&campaign, argv[3], initialize);
        if (valid && initialize && argc == 4)
        {
            printf("campaign=%s\n", campaign.digest);
            result = 0;
        }
        else if (valid && strcmp(argv[1], "report") == 0 && argc == 4)
        {
            result = campaign_report(&campaign) ? 0 : 1;
        }
        else if (valid && argc >= 6 && campaign_id(argv[4]) && campaign_id(argv[5]))
        {
            CampaignBlock* block = campaign_find_block(&campaign, argv[4]);
            valid = block != NULL;
            if (valid && strcmp(argv[1], "begin") == 0 && argc == 6)
            {
                result = campaign_begin(&campaign, block, argv[5]) ? 0 : 1;
            }
            else if (valid && strcmp(argv[1], "step") == 0 && argc >= 9 && campaign_id(argv[6]) && strcmp(argv[7], "--") == 0)
            {
                result = campaign_step(&campaign, block, argv[5], argv[6], &argv[8]);
            }
            else if (valid && strcmp(argv[1], "finish") == 0 && argc == 7)
            {
                result = campaign_finish(&campaign, block, argv[5], argv[6]) ? 0 : 1;
            }
        }
    }
    if (result == 2)
    {
        fprintf(stderr, "campaign: invalid command, contract or existing state\nusage: campaign init CONTRACT STATE | begin CONTRACT STATE BLOCK ATTEMPT | step CONTRACT STATE BLOCK ATTEMPT CASE -- COMMAND [ARG...] | finish CONTRACT STATE BLOCK ATTEMPT OUTCOMES_JSON | report CONTRACT STATE\n");
    }
    campaign_free(&campaign);
    return result;
}
