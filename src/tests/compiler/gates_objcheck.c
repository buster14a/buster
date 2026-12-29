// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The gate of wf_objcheck (#5837), which tests/compiler/gates.c includes: both paths' objects for the eight corpora
// (tools/dev/corpora.h), Lua's luac.c and the value fixtures, and clang -O0's for Lua and c-testsuite, are well formed
// but for what src/samples/compiler/objcheck/expected.tsv lists, and the checker rejects every fault seeded in shapes.c's
// objects. buster-opt also writes its own record of each object (#6014), and the two records of an object must have its
// hash and count the same functions. With --parent-cc and --parent-opt the drivers of another revision compile the same
// units, and their objects must be the same bytes (#6269).

#include "../../buster/tools/dev/corpora.h"

// ---------------------------------------------------------------------------
// Gate 10: the objects (#5837)
// ---------------------------------------------------------------------------

#define BUSTER_WF_OC_UNITS 4096u
#define BUSTER_WF_OC_CHUNK 32u
#define BUSTER_WF_OC_TIME "12:34:56"
#define BUSTER_WF_OC_MODES 3u
// The other revision's two modes stand behind this tree's and clang's, in the order of this tree's.
#define BUSTER_WF_OC_PARENT 3u
#define BUSTER_WF_OC_LEVELS 2u
#define BUSTER_WF_OC_ALL_MODES (BUSTER_WF_OC_PARENT + BUSTER_WF_OC_LEVELS)

// The corpora stand first, by their numbers in tools/dev/corpora.h. The rest are this gate's own.
enum WfOcGroup
{
    WF_OC_CORPORA = WF_CORPORA,
    WF_OC_SHAPES = WF_OC_CORPORA,
    WF_OC_VALUES,
    WF_OC_STRICT, // asm_ident.c, whose identifier is GNU C's keyword
    WF_OC_LUAC,   // Lua's other program
    WF_OC_GROUPS,
};
static const char* const wf_oc_own_groups[WF_OC_GROUPS - WF_OC_CORPORA] = { "shapes", "values", "values_c17", "luac" };
static const char* const wf_oc_modes[BUSTER_WF_OC_ALL_MODES] = { "O0", "O2", "clang-O0", "parent-O0", "parent-O2" };

// Filled before the pool's workers start.
static WfCorpus wf_oc_corpora[WF_CORPORA];

static const char* wf_oc_group(uint32_t group)
{
    return group < WF_OC_CORPORA ? wf_corpus_kinds[group].label : wf_oc_own_groups[group - WF_OC_CORPORA];
}

typedef struct WfOcUnit WfOcUnit;
struct WfOcUnit
{
    char* source;
    enum WfOcGroup group;
    uint32_t modes; // a mask
};

// One compiler run: up to BUSTER_WF_OC_CHUNK units of one group in one mode, into the group's directory.
typedef struct WfOcRun WfOcRun;
struct WfOcRun
{
    uint32_t mode;
    uint32_t first;
    uint32_t count;
};

// Filled before the pool's workers start.
static WfOcUnit wf_oc_units[BUSTER_WF_OC_UNITS];
static uint32_t wf_oc_count;
static WfOcRun wf_oc_runs[BUSTER_WF_OC_UNITS];

static void wf_oc_add(const char* source, enum WfOcGroup group, uint32_t modes)
{
    if (wf_oc_count < BUSTER_WF_OC_UNITS)
    {
        wf_oc_units[wf_oc_count] = (WfOcUnit){ .source = strdup(source), .group = group, .modes = modes };
        wf_oc_count += 1u;
    }
}

static void wf_oc_dir(const WfOptPool* pool, uint32_t mode, enum WfOcGroup group, char out[PATH_MAX])
{
    snprintf(out, PATH_MAX, "%.3000s/%s/%s", pool->dir, wf_oc_modes[mode], wf_oc_group((uint32_t)group));
}

// The name that a compiler gives the object of SOURCE.
static void wf_oc_object(const char* source, char out[256])
{
    const char* const slash = strrchr(source, '/');
    const char* const base = slash != NULL ? slash + 1 : source;
    snprintf(out, 256u, "%.*s.o", (int)(strlen(base) - 2u), base);
}

// Splits the units into runs, with the other revision's if PARENT. Those of a group are next to each other.
static uint32_t wf_oc_split(bool parent)
{
    uint32_t runs = 0u;
    for (uint32_t i = 0u; i < wf_oc_count;)
    {
        const WfOcUnit* const u = &wf_oc_units[i];
        uint32_t n = 1u;
        while (i + n < wf_oc_count && n < BUSTER_WF_OC_CHUNK && wf_oc_units[i + n].group == u->group)
        {
            n += 1u;
        }
        for (uint32_t m = 0u; m < (parent ? BUSTER_WF_OC_ALL_MODES : BUSTER_WF_OC_MODES); m += 1u)
        {
            if (((u->modes >> (m < BUSTER_WF_OC_PARENT ? m : m - BUSTER_WF_OC_PARENT)) & 1u) != 0u && runs < BUSTER_WF_OC_UNITS)
            {
                wf_oc_runs[runs] = (WfOcRun){ .mode = m, .first = i, .count = n };
                runs += 1u;
            }
        }
        i += n;
    }
    return runs;
}

// Whether NAME, a C file of src/samples/compiler/values, is not a unit for this gate: a harness, which clang compiles, a
// part that unity.c or limits_held.c includes, or asm_ident.c, which has a group of its own.
static bool wf_oc_is_no_unit(const char* name)
{
    static const char* const parts[] = { "unity_a.c", "unity_b.c", "unity_c.c", "asm_ident.c", "limits_held_body.c" };
    const size_t n = strlen(name);
    bool found = n > 7u && strcmp(name + n - 7u, "_main.c") == 0;
    for (uint32_t i = 0u; i < sizeof(parts) / sizeof(parts[0]); i += 1u)
    {
        found = found || strcmp(name, parts[i]) == 0;
    }
    return found;
}

// Adds DIR's C files. Of the value fixtures' directory, those that are units.
static void wf_oc_add_dir(const char* dir, enum WfOcGroup group, uint32_t modes)
{
    DIR* const d = opendir(dir);
    const struct dirent* de = NULL;
    while (d != NULL && (de = readdir(d)) != NULL)
    {
        const size_t n = strlen(de->d_name);
        char path[PATH_MAX + 256];
        snprintf(path, sizeof(path), "%s/%s", dir, de->d_name);
        if (n > 2u && strcmp(de->d_name + n - 2u, ".c") == 0 && (group != WF_OC_VALUES || !wf_oc_is_no_unit(de->d_name)))
        {
            wf_oc_add(path, group, modes);
        }
    }
    if (d != NULL)
    {
        closedir(d);
    }
}

// The file that buster-opt leaves run ITEM's records in.
static void wf_oc_run_record(const WfOptPool* pool, uint32_t item, char out[PATH_MAX])
{
    snprintf(out, PATH_MAX, "%.3000s/%s/%u.jsonl", pool->dir, wf_oc_modes[wf_oc_runs[item].mode], item);
}

// Where GROUP's units have to be compiled, or null for anywhere: the RAD Debugger's name their files from its build directory.
// Those get their objects by name, one unit a run.
static const char* wf_oc_place(enum WfOcGroup group)
{
    return group < WF_OC_CORPORA ? wf_oc_corpora[group].directory : NULL;
}

// Adds the flags that GROUP's units need to AV, from K on. Returns the count. Behind a corpus's own stand a time and a date, the
// same for each compiler: RAD's linker prints when it was compiled, so its objects would differ by the second. The timings leave
// that out, since asking for the time is a part of what they time.
static uint32_t wf_oc_flags(enum WfOcGroup group, char** av, uint32_t k)
{
    const WfCorpus* const corpus = group < WF_OC_CORPORA ? &wf_oc_corpora[group] : group == WF_OC_LUAC ? &wf_oc_corpora[WF_CORPUS_LUA33] : NULL;
    for (uint32_t i = 0u; corpus != NULL && i < corpus->flags.count; i += 1u)
    {
        av[k++] = corpus->flags.items[i];
    }
    if (group == WF_OC_STRICT)
    {
        av[k++] = "-std=c17";
    }
    av[k++] = "-D__TIME__=\"" BUSTER_WF_OC_TIME "\"";
    av[k++] = "-D__DATE__=\"Dec 24 2026\"";
    return k;
}

static bool wf_oc_compile(const WfOptPool* pool, uint32_t item)
{
    const WfGateCfg* const cfg = pool->cfg;
    const WfOcRun* const r = &wf_oc_runs[item];
    const WfOcUnit* const u = &wf_oc_units[r->first];
    char dir[PATH_MAX], log[PATH_MAX], object[PATH_MAX + 256], name[256], record[PATH_MAX], verify[PATH_MAX + 32];
    char* av[128];
    uint32_t k = 0u;
    const char* const place = wf_oc_place(u->group);
    wf_oc_dir(pool, r->mode, u->group, dir);
    snprintf(log, sizeof(log), "%s/objcheck.log", cfg->tmp_dir); // the worker's own: wf_opt_pool_run gives it another tmp_dir
    const bool parent = r->mode >= BUSTER_WF_OC_PARENT;
    const bool optimizing = r->mode == 1u || r->mode == BUSTER_WF_OC_PARENT + 1u;
    av[k++] = (char*)(r->mode == 2u ? cfg->clang_bin : optimizing ? (parent ? cfg->parent_opt_bin : cfg->wf_opt_cc_bin) : parent ? cfg->parent_cc_bin : cfg->wf_cc_bin);
    av[k++] = "-w";
    av[k++] = "-c";
    k = wf_oc_flags(u->group, av, k);
    av[k++] = optimizing ? "-O2" : "-O0"; // behind the corpus's own
    if (optimizing)
    {
        wf_oc_run_record(pool, item, record);
        snprintf(verify, sizeof(verify), "--opt-verify=%s", record);
        av[k++] = verify;
    }
    if (r->mode == 2u)
    {
        av[k++] = "-fno-pic";
    }
    for (uint32_t i = 0u; i < r->count; i += 1u)
    {
        av[k++] = wf_oc_units[r->first + i].source;
    }
    if (place != NULL)
    {
        wf_oc_object(u->source, name);
        snprintf(object, sizeof(object), "%s/%s", dir, name);
        av[k++] = "-o";
        av[k++] = object;
    }
    av[k] = NULL;
    const bool ok = wf_run_proc(av, place != NULL ? place : dir, NULL, log, log, NULL, 0u, 240u) == 0;
    if (!ok)
    {
        fprintf(stderr, "[objcheck] FAIL: %s can't compile %s or one of the %u after it:\n", wf_oc_modes[r->mode], u->source, r->count - 1u);
        wf_print_file_tail(log, 1024u);
    }
    return ok;
}

// Starts the check of the mode MODE's objects, which PRODUCER made, against the list of what doesn't pass. It leaves their
// records in MODE.jsonl.
static pid_t wf_oc_start(const WfOptPool* pool, uint32_t mode, const char* producer, const char* log)
{
    const WfGateCfg* const cfg = pool->cfg;
    char list[PATH_MAX], at[PATH_MAX + 1], record[PATH_MAX], expect[PATH_MAX + 64], jobs[16];
    snprintf(list, sizeof(list), "%.3000s/%s.list", pool->dir, wf_oc_modes[mode]);
    snprintf(at, sizeof(at), "@%s", list);
    snprintf(record, sizeof(record), "%.3000s/%s.jsonl", pool->dir, wf_oc_modes[mode]);
    snprintf(expect, sizeof(expect), "%s/src/samples/compiler/objcheck/expected.tsv", cfg->repo);
    const long cpus = sysconf(_SC_NPROCESSORS_ONLN);
    snprintf(jobs, sizeof(jobs), "%ld", cpus < 1 ? 1 : cpus > 16 ? 16 : cpus);
    FILE* const fp = fopen(list, "w");
    for (uint32_t i = 0u; fp != NULL && i < wf_oc_count; i += 1u)
    {
        if (((wf_oc_units[i].modes >> mode) & 1u) != 0u)
        {
            char dir[PATH_MAX], name[256];
            wf_oc_dir(pool, mode, wf_oc_units[i].group, dir);
            wf_oc_object(wf_oc_units[i].source, name);
            fprintf(fp, "%s/%s\n", dir, name);
        }
    }
    bool ok = fp != NULL && ferror(fp) == 0;
    ok = (fp == NULL || fclose(fp) == 0) && ok;
    char* av[16];
    uint32_t k = 0u;
    av[k++] = (char*)cfg->wf_objcheck_bin;
    av[k++] = "--jobs";
    av[k++] = jobs;
    av[k++] = "--mode";
    av[k++] = (char*)wf_oc_modes[mode];
    av[k++] = "--producer";
    av[k++] = (char*)producer;
    av[k++] = "--expect";
    av[k++] = expect;
    av[k++] = "--record";
    av[k++] = record;
    if (mode == 2u)
    {
        av[k++] = "--allow-epilogue-below-rsp";
    }
    av[k++] = at;
    av[k] = NULL;
    return ok ? wf_spawn_proc(av, cfg->tmp_dir, NULL, log, log, NULL, 0u, 120u) : -1;
}

// Waits for the check PID; its log says what it found.
static bool wf_oc_wait(pid_t pid, const char* what, const char* log)
{
    const bool ok = wf_wait_proc(pid) == 0;
    if (ok)
    {
        wf_print_file_lines(log, what, "wf_objcheck");
    }
    else
    {
        fprintf(stderr, "[objcheck] FAIL: %s:\n", what);
        wf_print_file_tail(log, 4096u);
    }
    return ok;
}

// The number after FIELD in the record LINE, or UINT32_MAX without that field.
static uint32_t wf_oc_number(const char* line, const char* field)
{
    const char* const at = strstr(line, field);
    return at != NULL ? (uint32_t)strtoul(at + strlen(field), NULL, 10) : UINT32_MAX;
}

// One record of an -O2 object.
typedef struct WfOcRow WfOcRow;
struct WfOcRow
{
    char* object;
    char hash[65];
    uint32_t functions;
    uint32_t checked;
    bool sound; // a pass that accounts for every function
};

// Adds the records of PATH to ROWS, of which there are COUNT. Returns how many there are then.
static uint32_t wf_oc_rows(const char* path, WfOcRow* rows, uint32_t count)
{
    static const char hash[] = "\"object_sha256\":\"";
    static const char object[] = "\"object\":\"";
    static char line[1u << 16];
    FILE* const fp = fopen(path, "r");
    while (fp != NULL && count < BUSTER_WF_OC_UNITS && fgets(line, sizeof(line), fp) != NULL)
    {
        const char* const h = strstr(line, hash);
        const char* const o = strstr(line, object);
        uint32_t left = 0u;
        for (const char* at = strstr(line, "{\"count\":"); at != NULL; at = strstr(at + 1, "{\"count\":"))
        {
            left += wf_oc_number(at, "{\"count\":");
        }
        WfOcRow* const row = &rows[count];
        *row = (WfOcRow){ .functions = wf_oc_number(line, ",\"functions\":"), .checked = wf_oc_number(line, ",\"checked\":") };
        snprintf(row->hash, sizeof(row->hash), "%.64s", h != NULL ? h + sizeof(hash) - 1u : "");
        row->object = o != NULL ? strndup(o + sizeof(object) - 1u, strcspn(o + sizeof(object) - 1u, "\"")) : strdup("");
        row->sound = row->functions != UINT32_MAX && row->checked + left == row->functions && strstr(line, "\"verdict\":\"pass\"") != NULL;
        count += 1u;
    }
    if (fp != NULL)
    {
        fclose(fp);
    }
    return count;
}

// Whether PATH is NAME or ends with it, after a slash.
static bool wf_oc_ends(const char* path, const char* name)
{
    const size_t n = strlen(path);
    const size_t m = strlen(name);
    return n >= m && strcmp(path + n - m, name) == 0 && (n == m || path[n - m - 1u] == '/');
}

// Whether MADE, buster-opt's records, and SEEN, wf_objcheck's, are one of each -O2 unit, in the units' order: the lists are
// read side by side, so a record twice in the place of another one doesn't fit, nor do two equal objects' with one of them
// missing. WHY says what is wrong.
static bool wf_oc_rows_fit(const WfOcRow* made, uint32_t made_count, const WfOcRow* seen, uint32_t seen_count, char why[512])
{
    uint32_t at = 0u;
    why[0] = '\0';
    for (uint32_t i = 0u; i < wf_oc_count && why[0] == '\0'; i += 1u)
    {
        if (((wf_oc_units[i].modes >> 1) & 1u) != 0u)
        {
            char name[256], place[320];
            wf_oc_object(wf_oc_units[i].source, name);
            snprintf(place, sizeof(place), "%s/%s/%s", wf_oc_modes[1], wf_oc_group((uint32_t)wf_oc_units[i].group), name);
            if (at >= made_count || !wf_oc_ends(made[at].object, name))
            {
                snprintf(why, 512u, "%s has no record from buster-opt in its place", place);
            }
            else if (at >= seen_count || !wf_oc_ends(seen[at].object, place))
            {
                snprintf(why, 512u, "%s has no record from wf_objcheck in its place", place);
            }
            else if (strcmp(made[at].hash, seen[at].hash) != 0 || strlen(made[at].hash) != 64u || made[at].functions != seen[at].functions)
            {
                snprintf(why, 512u, "%s: buster-opt's record has %s and %u functions, wf_objcheck's %s and %u", place, made[at].hash, made[at].functions,
                         seen[at].hash, seen[at].functions);
            }
            else if (!made[at].sound)
            {
                snprintf(why, 512u, "%s: buster-opt's record is no pass that accounts for its %u functions", place, made[at].functions);
            }
            at += 1u;
        }
    }
    if (why[0] == '\0' && (made_count != at || seen_count != at))
    {
        snprintf(why, 512u, "%u -O2 objects have %u records from buster-opt and %u from wf_objcheck", at, made_count, seen_count);
    }
    return why[0] == '\0';
}

// Whether wf_oc_rows_fit misses a record, with COUNT of them that fit: each one in turn is replaced by a copy of the next one,
// in buster-opt's list and in wf_objcheck's.
static bool wf_oc_rows_control(WfOcRow* made, WfOcRow* seen, uint32_t count)
{
    char why[512];
    bool ok = count > 1u;
    for (uint32_t i = 0u; i < 2u * count && ok; i += 1u)
    {
        WfOcRow* const rows = i < count ? made : seen;
        const uint32_t at = i % count;
        const WfOcRow gone = rows[at];
        rows[at] = rows[(at + 1u) % count];
        ok = !wf_oc_rows_fit(made, count, seen, count, why);
        rows[at] = gone;
        if (!ok)
        {
            fprintf(stderr, "[objcheck] FAIL: the join accepts another object's record twice in the place of %s's\n", gone.object);
        }
    }
    return ok;
}

// Joins the records of the RUNS runs' -O2 objects, which buster-opt wrote, with wf_objcheck's.
static bool wf_oc_join(const WfOptPool* pool, uint32_t runs)
{
    char path[PATH_MAX], why[512];
    WfOcRow* const made = (WfOcRow*)calloc(2u * BUSTER_WF_OC_UNITS, sizeof(*made));
    WfOcRow* const seen = made + BUSTER_WF_OC_UNITS;
    uint32_t made_count = 0u;
    uint32_t seen_count = 0u;
    uint32_t functions = 0u;
    uint32_t checked = 0u;
    bool ok = made != NULL;
    for (uint32_t r = 0u; ok && r < runs; r += 1u)
    {
        if (wf_oc_runs[r].mode == 1u)
        {
            wf_oc_run_record(pool, r, path);
            made_count = wf_oc_rows(path, made, made_count);
        }
    }
    if (ok)
    {
        snprintf(path, sizeof(path), "%.3000s/%s.jsonl", pool->dir, wf_oc_modes[1]);
        seen_count = wf_oc_rows(path, seen, 0u);
        ok = wf_oc_rows_fit(made, made_count, seen, seen_count, why);
        if (!ok)
        {
            fprintf(stderr, "[objcheck] FAIL: %s\n", why);
        }
    }
    ok = ok && wf_oc_rows_control(made, seen, made_count);
    for (uint32_t i = 0u; i < made_count; i += 1u)
    {
        functions += made[i].functions;
        checked += made[i].checked;
        free(made[i].object);
    }
    for (uint32_t i = 0u; i < seen_count; i += 1u)
    {
        free(seen[i].object);
    }
    if (ok)
    {
        printf("  [objcheck] buster-opt --opt-verify=FILE (#6014): %u objects have its record and wf_objcheck's, with one hash and one count of functions; %u of %u "
               "functions verified; one missing with another there twice is rejected PASS\n",
               made_count, checked, functions);
    }
    free(made);
    return ok;
}

// How many units of GROUP there are by the name NAME, or in all if it is NULL.
static uint32_t wf_oc_units_of(enum WfOcGroup group, const char* name)
{
    uint32_t count = 0u;
    for (uint32_t i = 0u; i < wf_oc_count; i += 1u)
    {
        const char* const slash = strrchr(wf_oc_units[i].source, '/');
        count += wf_oc_units[i].group == group && (name == NULL || strcmp(slash + 1, name) == 0) ? 1u : 0u;
    }
    return count;
}

// Whether the units are the whole inventory, each once: tools/dev/corpora.h's counts, and every value fixture that the
// values suite lists (wf_vl_units). A file of that directory that isn't a unit is one of wf_oc_is_no_unit's. WHY says
// what is wrong.
static bool wf_oc_reconcile(char why[256])
{
    why[0] = '\0';
    for (uint32_t g = 0u; g < WF_OC_GROUPS; g += 1u)
    {
        const uint32_t have = wf_oc_units_of((enum WfOcGroup)g, NULL);
        const uint32_t pinned = g < WF_OC_CORPORA ? wf_corpus_kinds[g].units : 1u;
        if (g != WF_OC_VALUES && have != pinned)
        {
            snprintf(why, 256u, "%s has %u units and not %u", wf_oc_group(g), have, pinned);
        }
    }
    // Two units of one name would have one object.
    for (uint32_t i = 0u; i < wf_oc_count; i += 1u)
    {
        const char* const name = strrchr(wf_oc_units[i].source, '/') + 1;
        if (wf_oc_units_of(wf_oc_units[i].group, name) != 1u)
        {
            snprintf(why, 256u, "%s has %.100s more than once", wf_oc_group((uint32_t)wf_oc_units[i].group), name);
        }
    }
    for (uint32_t i = 0u; i < BUSTER_WF_FX_COUNT(wf_vl_units); i += 1u)
    {
        // NAME_crlf and NAME_blank are NAME with other line ends or splices, which the values suite makes.
        const char* const listed = wf_vl_units[i].name;
        const size_t stem = wf_vl_stem(listed);
        char name[300];
        snprintf(name, sizeof(name), "%.*s.c", (int)stem, listed);
        const enum WfOcGroup group = strcmp(name, "asm_ident.c") == 0 ? WF_OC_STRICT : WF_OC_VALUES;
        if (wf_oc_units_of(group, name) != 1u)
        {
            snprintf(why, 256u, "the values suite lists %.100s, which isn't here", name);
        }
    }
    return why[0] == '\0';
}

// Whether wf_oc_reconcile misses a unit: the first one of each group is taken away in turn, for the value fixtures
// dense.c, which the values suite lists, and a second one of a name is added.
static bool wf_oc_reconcile_control(void)
{
    char why[256];
    bool ok = true;
    for (uint32_t g = 0u; g < WF_OC_GROUPS; g += 1u)
    {
        uint32_t i = 0u;
        while (i < wf_oc_count && (wf_oc_units[i].group != (enum WfOcGroup)g || (g == WF_OC_VALUES && strstr(wf_oc_units[i].source, "/dense.c") == NULL)))
        {
            i += 1u;
        }
        const uint32_t last = wf_oc_count - 1u;
        const WfOcUnit gone = wf_oc_units[i];
        wf_oc_units[i] = wf_oc_units[last];
        wf_oc_count = last;
        if (wf_oc_reconcile(why))
        {
            fprintf(stderr, "[objcheck] FAIL: the inventory doesn't miss %s\n", gone.source);
            ok = false;
        }
        wf_oc_count = last + 1u;
        wf_oc_units[i] = gone;
    }
    const WfOcUnit twice = wf_oc_units[0];
    wf_oc_units[0] = wf_oc_units[1];
    if (wf_oc_reconcile(why))
    {
        fprintf(stderr, "[objcheck] FAIL: the inventory accepts a unit twice\n");
        ok = false;
    }
    wf_oc_units[0] = twice;
    return ok;
}

// Writes TEXT into the file at PATH.
static bool wf_oc_write(const char* path, const char* text)
{
    FILE* const file = fopen(path, "w");
    const bool written = file != NULL && fputs(text, file) != EOF;
    return (file == NULL || fclose(file) == 0) && written;
}

// Whether the headers from outside of a corpus's trees are found: one more, whose name has a space, counts once though the unit
// has it twice, and so do its bytes. If it isn't there, or if clang fails without a word, nothing is said of the headers.
static bool wf_oc_machine_control(const WfOptPool* pool, WfCorpus* corpus)
{
    char* const unit = corpus->units.items[0];
    char* const header = wf_corpora_text("%.3000s/one more.h", pool->dir);
    const char* const clang = pool->cfg->clang_bin;
    uint32_t count[3] = { 0u };
    char hash[3][17];
    bool ok = wf_corpora_machine(corpus, clang, &count[0], hash[0]) && count[0] != 0u;
    corpus->units.items[0] = wf_corpora_text("%.3000s/more.c", pool->dir);
    ok = ok && wf_oc_write(corpus->units.items[0], wf_corpora_text("#include \"%s\"\n#include \"one more.h\"\n#include \"one more.h\"\n", unit)) && wf_oc_write(header, "extern int one;\n");
    ok = ok && wf_corpora_machine(corpus, clang, &count[1], hash[1]) && count[1] == count[0] + 1u && strcmp(hash[0], hash[1]) != 0;
    ok = ok && wf_oc_write(header, "extern int two;\n") && wf_corpora_machine(corpus, clang, &count[2], hash[2]) && count[2] == count[1] && strcmp(hash[1], hash[2]) != 0;
    ok = ok && remove(header) == 0 && !wf_corpora_machine(corpus, clang, &count[2], hash[2]);
    corpus->units.items[0] = unit;
    ok = ok && !wf_corpora_machine(corpus, "/bin/false", &count[2], hash[2]) && !wf_corpora_machine(corpus, "/no/clang", &count[2], hash[2]);
    if (!ok)
    {
        fprintf(stderr, "[objcheck] FAIL: a header of the machine isn't counted, or its bytes aren't, or a missing one isn't noticed\n");
    }
    return ok;
}

// Whether a corpus that isn't the table's is found: Lua's with the same files elsewhere passes, also with an empty directory more.
// It fails with a file in that, with a link, with a directory that can't be read, with one byte of a unit or of a header changed,
// with another file in a unit's place, and with a flag that is another one or gone.
static bool wf_oc_corpora_control(const WfOptPool* pool)
{
    static const char* const names[2] = { "lapi.c", "luaconf.h" };
    char copy[PATH_MAX], hash[17];
    snprintf(copy, sizeof(copy), "%.3000s/lua-copy", pool->dir);
    WfCorporaRoots roots = *wf_oc_corpora[WF_CORPUS_LUA33].roots;
    char* av[] = { "/bin/cp", "-r", (char*)roots.lua, copy, NULL };
    bool ok = wf_run_proc(av, NULL, NULL, NULL, NULL, NULL, 0u, 60u) == 0;
    roots.lua = copy;
    WfCorpus corpus = wf_corpora_load(&roots, WF_CORPUS_LUA33);
    ok = ok && wf_corpora_check(&corpus, hash) == NULL;
    char* const empty = wf_corpora_text("%s/empty", copy);
    char* const more = wf_corpora_text("%s/more.h", empty);
    ok = ok && mkdir(empty, 0755) == 0 && wf_corpora_check(&corpus, hash) == NULL;
    FILE* const added = ok ? fopen(more, "w") : NULL;
    ok = added != NULL && fclose(added) == 0 && wf_corpora_check(&corpus, hash) != NULL && remove(more) == 0;
    ok = ok && symlink("../lapi.c", more) == 0 && wf_corpora_check(&corpus, hash) != NULL && remove(more) == 0 && wf_corpora_check(&corpus, hash) == NULL;
    // Root reads that directory all the same.
    ok = ok && chmod(empty, 0) == 0 && (geteuid() == 0u || wf_corpora_check(&corpus, hash) != NULL) && chmod(empty, 0755) == 0 && wf_corpora_check(&corpus, hash) == NULL;
    for (uint32_t i = 0u; ok && i < 2u; i += 1u)
    {
        FILE* const file = fopen(wf_corpora_text("%s/%s", copy, names[i]), "r+b");
        const int byte = file != NULL && fseek(file, 100L, SEEK_SET) == 0 ? fgetc(file) : EOF;
        ok = byte != EOF && fseek(file, 100L, SEEK_SET) == 0 && fputc(byte ^ 1, file) != EOF && fflush(file) == 0 && wf_corpora_check(&corpus, hash) != NULL;
        ok = ok && fseek(file, 100L, SEEK_SET) == 0 && fputc(byte, file) != EOF;
        ok = (file == NULL || fclose(file) == 0) && ok && wf_corpora_check(&corpus, hash) == NULL;
    }
    char* const unit = corpus.units.count != 0u ? corpus.units.items[0] : NULL;
    if (ok)
    {
        corpus.units.items[0] = wf_corpora_text("%s/luac.c", copy);
        ok = wf_corpora_check(&corpus, hash) != NULL;
        corpus.units.items[0] = unit;
    }
    for (uint32_t i = 0u; ok && i < corpus.flags.count; i += 1u)
    {
        char* const flag = corpus.flags.items[i];
        corpus.flags.items[i] = wf_corpora_text("%sX", flag);
        ok = wf_corpora_check(&corpus, hash) != NULL;
        corpus.flags.items[i] = flag;
    }
    const bool machine = !ok || wf_oc_machine_control(pool, &corpus);
    corpus.flags.count -= ok ? 1u : 0u;
    ok = ok && wf_corpora_check(&corpus, hash) != NULL;
    if (!ok)
    {
        fprintf(stderr, "[objcheck] FAIL: the corpora's check misses another file, header or flag, or refuses a copy\n");
    }
    return ok && machine;
}

// Loads the eight corpora from cfg's directories and compares each with the table.
static bool wf_oc_load(const WfGateCfg* cfg, WfCorporaRoots* roots)
{
    // What tools/dev/corpora.h has of the RAD Debugger's flags stands first in cfg's: -nostdinc, -I../src and
    // -I../local.
    *roots = (WfCorporaRoots){ .corpus = cfg->corpus, .lua = cfg->lua_src, .ctest = cfg->ctest, .rad = cfg->rad_tree, .headers = cfg->rad_inc + 3, .header_count = cfg->rad_inc_count - 3u };
    bool ok = cfg->rad_inc_count > 3u && strcmp(cfg->rad_inc[2], "-I../local") == 0;
    for (uint32_t c = 0u; c < WF_CORPORA; c += 1u)
    {
        char hash[17];
        wf_oc_corpora[c] = wf_corpora_load(roots, (WfCorpusId)c);
        const char* const wrong = wf_corpora_check(&wf_oc_corpora[c], hash);
        if (wrong != NULL)
        {
            fprintf(stderr, "[corpora] FAIL: %s\n", wrong);
            ok = false;
        }
    }
    return ok;
}

// Adds every group's units, the largest first, so that no worker ends with one of them.
static bool wf_oc_collect(const WfGateCfg* cfg)
{
    static const WfCorpusId order[WF_CORPORA] = {
        WF_CORPUS_RADDBG, WF_CORPUS_SQLITE3, WF_CORPUS_RADBIN, WF_CORPUS_LNK, WF_CORPUS_SHELL, WF_CORPUS_CTEST220, WF_CORPUS_LUA33, WF_CORPUS_MUSL1336,
    };
    char path[PATH_MAX + 64], why[256];
    wf_oc_count = 0u;
    for (uint32_t c = 0u; c < WF_CORPORA; c += 1u)
    {
        const WfTexts* const units = &wf_oc_corpora[order[c]].units;
        for (uint32_t i = 0u; i < units->count; i += 1u)
        {
            wf_oc_add(units->items[i], (enum WfOcGroup)order[c], order[c] == WF_CORPUS_LUA33 || order[c] == WF_CORPUS_CTEST220 ? 7u : 3u);
        }
    }
    snprintf(path, sizeof(path), "%s/src/samples/compiler/objcheck", cfg->repo);
    wf_oc_add_dir(path, WF_OC_SHAPES, 7u);
    snprintf(path, sizeof(path), "%s/src/samples/compiler/values", cfg->repo);
    wf_oc_add_dir(path, WF_OC_VALUES, 3u);
    snprintf(path, sizeof(path), "%s/src/samples/compiler/values/asm_ident.c", cfg->repo);
    wf_oc_add(path, WF_OC_STRICT, 3u);
    snprintf(path, sizeof(path), "%s/luac.c", cfg->lua_src);
    wf_oc_add(path, WF_OC_LUAC, 7u);
    bool ok = wf_oc_reconcile(why);
    if (!ok)
    {
        fprintf(stderr, "[objcheck] FAIL: the inventory: %s\n", why);
    }
    ok = ok && wf_oc_reconcile_control();
    if (ok)
    {
        printf("  [objcheck] inventory: %u units, %u of them value fixtures; one missing in any group, or there twice, is rejected PASS\n", wf_oc_count,
               wf_oc_units_of(WF_OC_VALUES, NULL) + 1u);
    }
    return ok;
}

// How many files DIR has.
static uint32_t wf_oc_files_in(const char* dir)
{
    uint32_t count = 0u;
    DIR* const d = opendir(dir);
    const struct dirent* de = NULL;
    while (d != NULL && (de = readdir(d)) != NULL)
    {
        count += de->d_name[0] != '.' ? 1u : 0u;
    }
    if (d != NULL)
    {
        closedir(d);
    }
    return count;
}

// The objects of a unit at LEVEL: this tree's, and the other revision's.
static void wf_oc_pair(const WfOptPool* pool, uint32_t level, uint32_t unit, char paths[2][PATH_MAX + 260])
{
    char dir[PATH_MAX], name[256];
    wf_oc_object(wf_oc_units[unit].source, name);
    for (uint32_t side = 0u; side < 2u; side += 1u)
    {
        wf_oc_dir(pool, level + (side != 0u ? BUSTER_WF_OC_PARENT : 0u), wf_oc_units[unit].group, dir);
        snprintf(paths[side], sizeof(paths[side]), "%s/%s", dir, name);
    }
}

// The first unit of a group.
static uint32_t wf_oc_first(enum WfOcGroup group)
{
    uint32_t i = 0u;
    while (i + 1u < wf_oc_count && wf_oc_units[i].group != group)
    {
        i += 1u;
    }
    return i;
}

// Whether the units of the mode LEVEL have one object from this tree's driver and one from the other revision's, with the same
// bytes, and neither has another one. COMPARED counts them. Unless QUIET it names the first ten that differ.
static bool wf_oc_same_level(const WfOptPool* pool, uint32_t level, bool quiet, uint32_t* compared)
{
    uint32_t wrong = 0u;
    *compared = 0u;
    for (uint32_t g = 0u; g < WF_OC_GROUPS; g += 1u)
    {
        char dirs[2][PATH_MAX];
        uint32_t units = 0u;
        wf_oc_dir(pool, level, (enum WfOcGroup)g, dirs[0]);
        wf_oc_dir(pool, BUSTER_WF_OC_PARENT + level, (enum WfOcGroup)g, dirs[1]);
        for (uint32_t i = 0u; i < wf_oc_count; i += 1u)
        {
            if (wf_oc_units[i].group == (enum WfOcGroup)g && ((wf_oc_units[i].modes >> level) & 1u) != 0u)
            {
                char name[256], paths[2][PATH_MAX + 260];
                wf_oc_object(wf_oc_units[i].source, name);
                wf_oc_pair(pool, level, i, paths);
                const bool there = wf_path_exists(paths[0]) && wf_path_exists(paths[1]);
                const bool same = there && wf_files_equal(paths[0], paths[1]);
                if (!same && !quiet && wrong < 10u)
                {
                    fprintf(stderr, "[objcheck] FAIL: %s/%s/%s %s the other revision's\n", wf_oc_modes[level], wf_oc_group(g), name, there ? "isn't" : "is missing, or");
                }
                wrong += same ? 0u : 1u;
                units += 1u;
            }
        }
        for (uint32_t side = 0u; side < 2u; side += 1u)
        {
            const uint32_t files = wf_oc_files_in(dirs[side]);
            if (files != units)
            {
                wrong += 1u;
                if (!quiet)
                {
                    fprintf(stderr, "[objcheck] FAIL: %s has %u objects for %u units\n", dirs[side], files, units);
                }
            }
        }
        *compared += units;
    }
    return wrong == 0u && *compared != 0u;
}

// Changes one bit of a file, or changes it back.
static bool wf_oc_flip(const char* path)
{
    FILE* const file = fopen(path, "r+b");
    const int byte = file != NULL && fseek(file, 100L, SEEK_SET) == 0 ? fgetc(file) : EOF;
    const bool ok = byte != EOF && fseek(file, 100L, SEEK_SET) == 0 && fputc(byte ^ 1, file) != EOF;
    return (file == NULL || fclose(file) == 0) && ok;
}

// Whether wf_oc_same_level finds what is wrong with one of the other revision's objects: a changed bit, in each group in turn,
// a missing object, and one that no unit has.
static bool wf_oc_same_control(const WfOptPool* pool, uint32_t level)
{
    char dir[PATH_MAX], name[256], object[PATH_MAX + 260], elsewhere[PATH_MAX + 32], another[PATH_MAX + 32];
    uint32_t compared = 0u;
    bool ok = true;
    for (uint32_t g = 0u; ok && g < WF_OC_GROUPS; g += 1u)
    {
        const uint32_t i = wf_oc_first((enum WfOcGroup)g);
        wf_oc_dir(pool, BUSTER_WF_OC_PARENT + level, (enum WfOcGroup)g, dir);
        wf_oc_object(wf_oc_units[i].source, name);
        snprintf(object, sizeof(object), "%s/%s", dir, name);
        ok = wf_oc_units[i].group == (enum WfOcGroup)g && wf_oc_flip(object) && !wf_oc_same_level(pool, level, true, &compared) && wf_oc_flip(object);
        if (!ok)
        {
            fprintf(stderr, "[objcheck] FAIL: a changed bit in %s's %s isn't noticed\n", wf_oc_group(g), name);
        }
    }
    snprintf(elsewhere, sizeof(elsewhere), "%.3000s/kept.o", pool->dir);
    snprintf(another, sizeof(another), "%s/another.o", dir);
    ok = ok && wf_copy_file(object, elsewhere) && unlink(object) == 0 && !wf_oc_same_level(pool, level, true, &compared);
    ok = ok && wf_copy_file(elsewhere, object) && wf_oc_same_level(pool, level, true, &compared);
    ok = ok && wf_copy_file(elsewhere, another) && !wf_oc_same_level(pool, level, true, &compared) && unlink(another) == 0;
    if (!ok)
    {
        fprintf(stderr, "[objcheck] FAIL: the comparison with the other revision's objects misses a changed bit, a missing object or one too many at %s\n", wf_oc_modes[level]);
    }
    return ok;
}

// Whether the file at PATH has TEXT anywhere.
static bool wf_oc_holds(const char* path, const char* text)
{
    struct stat status;
    FILE* const file = fopen(path, "rb");
    const size_t bytes = file != NULL && fstat(fileno(file), &status) == 0 ? (size_t)status.st_size : 0u;
    char* const all = malloc(bytes + 1u);
    const bool found = all != NULL && file != NULL && fread(all, 1u, bytes, file) == bytes && memmem(all, bytes, text, strlen(text)) != NULL;
    free(all);
    if (file != NULL)
    {
        fclose(file);
    }
    return found;
}

// Whether RAD's linker has the fixed time in all its objects. Without it two of them would differ by chance.
static bool wf_oc_same_clock(const WfOptPool* pool)
{
    const uint32_t unit = wf_oc_first((enum WfOcGroup)WF_CORPUS_LNK);
    bool ok = true;
    for (uint32_t level = 0u; level < BUSTER_WF_OC_LEVELS; level += 1u)
    {
        char paths[2][PATH_MAX + 260];
        wf_oc_pair(pool, level, unit, paths);
        ok = ok && wf_oc_holds(paths[0], BUSTER_WF_OC_TIME) && wf_oc_holds(paths[1], BUSTER_WF_OC_TIME);
    }
    if (!ok)
    {
        fprintf(stderr, "[objcheck] FAIL: RAD's linker doesn't have the fixed time " BUSTER_WF_OC_TIME ", so its objects can differ by chance\n");
    }
    return ok;
}

// Says what was compared: the corpora with their hashes, the headers of this machine that they read, which are in no corpus's
// hash, and what the gate compiles besides.
static void wf_oc_same_corpora(const WfGateCfg* cfg)
{
    printf("  [objcheck]   corpora:");
    for (uint32_t c = 0u; c < WF_CORPORA; c += 1u)
    {
        char hash[17];
        wf_corpus_hash(&wf_oc_corpora[c], hash);
        printf("%s %s (%u units, %s)", c != 0u ? "," : "", wf_corpus_kinds[c].label, wf_oc_corpora[c].units.count, hash);
    }
    printf("\n  [objcheck]   this machine's headers in them, for both sides the same:");
    const char* between = "";
    for (uint32_t c = 0u; c < WF_CORPORA; c += 1u)
    {
        char hash[17];
        uint32_t headers = 0u;
        const bool told = wf_corpora_machine(&wf_oc_corpora[c], cfg->clang_bin, &headers, hash);
        if (!told || headers != 0u)
        {
            printf("%s %s (%u, %s)", between, wf_corpus_kinds[c].label, headers, told ? hash : "clang doesn't say");
            between = ",";
        }
    }
    printf("\n  [objcheck]   besides:");
    for (uint32_t g = WF_OC_CORPORA; g < WF_OC_GROUPS; g += 1u)
    {
        printf("%s %s (%u units)", g != WF_OC_CORPORA ? "," : "", wf_oc_group(g), wf_oc_units_of((enum WfOcGroup)g, NULL));
    }
    printf("\n");
}

// Says which revisions' drivers were compared, with the first digits of their hashes. same-code leaves the other one's commit
// and tree beside its drivers.
// The same for src/buster/tools/ci/receipt.c: a tree with changes that aren't committed is no revision, and its hash
// says so.
static void wf_oc_same_drivers(const WfGateCfg* cfg)
{
    const char* const paths[2][2] = { { cfg->wf_cc_bin, cfg->wf_opt_cc_bin }, { cfg->parent_cc_bin, cfg->parent_opt_bin } };
    char revisions[2][256] = { "no commit", "no known commit" };
    char* av[] = { "/bin/sh", "-c", "cd \"$1\" && echo \"$(git rev-parse HEAD) $(git rev-parse 'HEAD^{tree}')$(git diff --quiet HEAD || echo ' and changes')\" | tr -d '\\n'", "sh", (char*)cfg->repo, NULL };
    (void)wf_capture(cfg, av, NULL, 0u, revisions[0], sizeof(revisions[0]));
    const char* const slash = strrchr(cfg->parent_cc_bin, '/');
    FILE* const file = slash != NULL ? fopen(wf_corpora_text("%.*s/revision", (int)(slash - cfg->parent_cc_bin), cfg->parent_cc_bin), "r") : NULL;
    if (file != NULL)
    {
        if (fgets(revisions[1], sizeof(revisions[1]), file) != NULL)
        {
            revisions[1][strcspn(revisions[1], "\n")] = '\0';
        }
        fclose(file);
    }
    for (uint32_t side = 0u; side < 2u; side += 1u)
    {
        char hash[2][65];
        (void)wf_corpora_file(paths[side][0], hash[0]);
        (void)wf_corpora_file(paths[side][1], hash[1]);
        printf("  [objcheck]   %s (commit and tree): %s, buster-cc %.16s, buster-opt %.16s\n", side == 0u ? "this tree" : "the other revision", revisions[side], hash[0], hash[1]);
        const char* const name = side == 0u ? "head" : "base";
        char* const changes = strstr(revisions[side], " and changes");
        if (changes != NULL)
        {
            (void)strcpy(changes, "+changes");
        }
        printf("evidence %s %s\nevidence program %s buster-cc %.16s\nevidence program %s buster-opt %.16s\n", name, revisions[side], name, hash[0], name, hash[1]);
    }
    for (uint32_t c = 0u; c < WF_CORPORA; c += 1u)
    {
        char hash[17];
        wf_corpus_hash(&wf_oc_corpora[c], hash);
        printf("evidence input %s %s\n", wf_corpus_kinds[c].label, hash);
        for (uint32_t level = 0u; level < BUSTER_WF_OC_LEVELS; level += 1u)
        {
            uint32_t units = 0u;
            for (uint32_t i = 0u; i < wf_oc_count; i += 1u)
            {
                units += wf_oc_units[i].group == (enum WfOcGroup)c && ((wf_oc_units[i].modes >> level) & 1u) != 0u ? 1u : 0u;
            }
            printf("evidence result objects %s O%u same %u\n", wf_corpus_kinds[c].label, 2u * level, units);
        }
    }
    char version[256] = "";
    char* const which[] = { "/bin/sh", "-c", "c=$(command -v \"$1\") && \"$c\" --version | head -n 1 | tr -d '\\n' && printf ', %.16s' \"$(sha256sum \"$(realpath \"$c\")\")\"", "sh", (char*)cfg->clang_bin, NULL };
    if (wf_capture(cfg, which, NULL, 0u, version, sizeof(version)))
    {
        printf("  [objcheck]   %s\n", version);
        printf("evidence toolchain clang %s\n", strlen(version) > 16u ? version + strlen(version) - 16u : "unknown");
    }
    printf("evidence end\n");
}

// The objects of both revisions' drivers, at both levels.
static bool wf_oc_same(const WfOptPool* pool)
{
    uint32_t compared[BUSTER_WF_OC_LEVELS] = { 0u };
    bool ok = wf_oc_same_clock(pool);
    for (uint32_t level = 0u; level < BUSTER_WF_OC_LEVELS; level += 1u)
    {
        ok = wf_oc_same_level(pool, level, false, &compared[level]) && ok;
    }
    for (uint32_t level = 0u; ok && level < BUSTER_WF_OC_LEVELS; level += 1u)
    {
        ok = wf_oc_same_control(pool, level);
    }
    if (ok)
    {
        printf("  [objcheck] the other revision's drivers give the same objects, byte for byte: %u at -O0 and %u at -O2, none refused and none different; a changed bit in any group, a "
               "missing object and one too many are rejected PASS\n",
               compared[0], compared[1]);
        wf_oc_same_corpora(pool->cfg);
        wf_oc_same_drivers(pool->cfg);
    }
    return ok;
}

// Parallel -g1 corpus check (#6604): compiles every O0 corpus/fixture unit with -g1, checks llvm-dwarfdump --verify
// (0 warnings/errors), readelf --debug-dump (0 stderr), and llvm-objcopy --strip-debug byte-identity vs plain O0.
static WfOcRun wf_oc_dbg_runs[BUSTER_WF_OC_UNITS];
static char wf_oc_dwarfdump[PATH_MAX];
static char wf_oc_objcopy[PATH_MAX];

static bool wf_oc_dbg_run(const WfOptPool* pool, uint32_t item)
{
    const WfGateCfg* const cfg = pool->cfg;
    const WfOcRun* const r = &wf_oc_dbg_runs[item];
    const WfOcUnit* const u = &wf_oc_units[r->first];
    char gdir[PATH_MAX];
    char pdir[PATH_MAX];
    char log[PATH_MAX];
    char r_out[PATH_MAX];
    char r_err[PATH_MAX];
    char obj[BUSTER_WF_OC_CHUNK][PATH_MAX + 256];
    char pobj[BUSTER_WF_OC_CHUNK][PATH_MAX + 256];
    char name[256];
    char* av[128];
    uint32_t k = 0u;
    const char* const place = wf_oc_place(u->group);
    snprintf(gdir, sizeof(gdir), "%.3000s/O0-g1/%s", pool->dir, wf_oc_group((uint32_t)u->group));
    wf_oc_dir(pool, 0u, u->group, pdir);
    snprintf(log, sizeof(log), "%s/objcheck_dbg.log", cfg->tmp_dir);
    snprintf(r_out, sizeof(r_out), "%s/objcheck_dbg_re.out", cfg->tmp_dir);
    snprintf(r_err, sizeof(r_err), "%s/objcheck_dbg_re.err", cfg->tmp_dir);

    av[k++] = (char*)cfg->wf_cc_bin;
    av[k++] = "-w";
    av[k++] = "-c";
    av[k++] = "-g1";
    k = wf_oc_flags(u->group, av, k);
    av[k++] = "-O0";
    for (uint32_t i = 0u; i < r->count; i += 1u)
    {
        av[k++] = wf_oc_units[r->first + i].source;
        wf_oc_object(wf_oc_units[r->first + i].source, name);
        snprintf(obj[i], sizeof(obj[i]), "%s/%s", gdir, name);
        snprintf(pobj[i], sizeof(pobj[i]), "%s/%s", pdir, name);
    }
    if (place != NULL)
    {
        av[k++] = "-o";
        av[k++] = obj[0];
    }
    av[k] = NULL;
    bool ok = wf_run_proc(av, place != NULL ? place : gdir, NULL, log, log, NULL, 0u, 240u) == 0;
    if (!ok)
    {
        fprintf(stderr, "[objcheck] FAIL: buster-cc -g1 failed on %s or one of the %u after it:\n", u->source, r->count - 1u);
        wf_print_file_tail(log, 1024u);
    }
    if (ok)
    {
        // Batch llvm-dwarfdump --verify across the chunk.
        k = 0u;
        av[k++] = wf_oc_dwarfdump;
        av[k++] = "--verify";
        for (uint32_t i = 0u; i < r->count; i += 1u)
        {
            av[k++] = obj[i];
        }
        av[k] = NULL;
        ok = wf_run_proc(av, cfg->tmp_dir, NULL, log, log, NULL, 0u, 240u) == 0;
        if (ok)
        {
            char* const txt = wf_dg_read_all(log, NULL);
            if (txt == NULL || strstr(txt, "warning:") != NULL || strstr(txt, "error:") != NULL || strstr(txt, "Error:") != NULL)
            {
                ok = false;
            }
            free(txt);
        }
        if (!ok)
        {
            fprintf(stderr, "[objcheck] FAIL: llvm-dwarfdump --verify -g1 on %s (+%u):\n", u->source, r->count - 1u);
            wf_print_file_tail(log, 2048u);
        }
    }
    if (ok)
    {
        // Batch readelf --debug-dump across the chunk (empty stderr required).
        k = 0u;
        av[k++] = "readelf";
        av[k++] = "--debug-dump=info,line,abbrev,ranges,aranges";
        for (uint32_t i = 0u; i < r->count; i += 1u)
        {
            av[k++] = obj[i];
        }
        av[k] = NULL;
        struct stat st = { 0 };
        ok = wf_run_proc(av, cfg->tmp_dir, NULL, r_out, r_err, NULL, 0u, 240u) == 0 && stat(r_err, &st) == 0 && st.st_size == 0;
        if (!ok)
        {
            fprintf(stderr, "[objcheck] FAIL: readelf --debug-dump -g1 on %s (+%u):\n", u->source, r->count - 1u);
            wf_print_file_tail(r_err, 2048u);
        }
    }
    if (ok)
    {
        char sa[PATH_MAX];
        char sb[PATH_MAX];
        snprintf(sa, sizeof(sa), "%s/strip_plain.o", cfg->tmp_dir);
        snprintf(sb, sizeof(sb), "%s/strip_g1.o", cfg->tmp_dir);
        for (uint32_t i = 0u; i < r->count && ok; i += 1u)
        {
            char* const av_a[] = { wf_oc_objcopy, "--strip-debug", pobj[i], sa, NULL };
            char* const av_b[] = { wf_oc_objcopy, "--strip-debug", obj[i], sb, NULL };
            ok = wf_run_proc(av_a, cfg->tmp_dir, NULL, log, log, NULL, 0u, 60u) == 0 &&
                 wf_run_proc(av_b, cfg->tmp_dir, NULL, log, log, NULL, 0u, 60u) == 0 &&
                 wf_files_equal(sa, sb);
            if (!ok)
            {
                fprintf(stderr, "[objcheck] FAIL: -g1 strip-debug mismatch vs plain on %s\n", wf_oc_units[r->first + i].source);
            }
        }
    }
    return ok;
}

static bool wf_oc_check_debug_corpora(WfOptPool* pool, uint32_t total_runs)
{
    const WfGateCfg* const cfg = pool->cfg;
    wf_dg_sibling(cfg->clang_bin, "llvm-dwarfdump", wf_oc_dwarfdump, NULL);
    wf_dg_sibling(cfg->clang_bin, "llvm-objcopy", wf_oc_objcopy, NULL);
    bool ok = true;
    for (uint32_t g = 0u; g < WF_OC_GROUPS; g += 1u)
    {
        char dir[PATH_MAX];
        snprintf(dir, sizeof(dir), "%.3000s/O0-g1/%s", pool->dir, wf_oc_group(g));
        ok = ok && wf_mkdir_p(dir);
    }
    uint32_t dbg_runs = 0u;
    uint32_t dbg_units = 0u;
    for (uint32_t i = 0u; i < total_runs; i += 1u)
    {
        if (wf_oc_runs[i].mode == 0u)
        {
            wf_oc_dbg_runs[dbg_runs++] = wf_oc_runs[i];
            dbg_units += wf_oc_runs[i].count;
        }
    }
    *pool->passed = 0u;
    pool->count = ok ? dbg_runs : 0u;
    ok = ok && wf_opt_pool_run(pool, wf_oc_dbg_run);
    if (ok)
    {
        printf("  [objcheck] -g1 DWARF 5 across all corpora (%u units): llvm-dwarfdump --verify, readelf and strip-debug byte-identity vs plain PASS\n", dbg_units);
    }
    return ok;
}

static bool wf_gate_objcheck(const WfGateCfg* cfg)
{
    WfOptPool pool;
    WfCorporaRoots roots;
    char clang[PATH_MAX], dir[PATH_MAX], log[BUSTER_WF_OC_MODES + 1u][PATH_MAX], shapes[2][PATH_MAX + 16];
    const bool parent = cfg->parent_cc_bin[0] != '\0';
    bool ok = wf_opt_pool_open(&pool, cfg, "objcheck") && wf_build_wait(cfg, 17u) && wf_oc_load(cfg, &roots) && wf_oc_corpora_control(&pool) && wf_oc_collect(cfg);
    for (uint32_t m = 0u; m < BUSTER_WF_OC_ALL_MODES; m += 1u)
    {
        for (uint32_t g = 0u; g < WF_OC_GROUPS; g += 1u)
        {
            wf_oc_dir(&pool, m, (enum WfOcGroup)g, dir);
            ok = ok && wf_mkdir_p(dir);
        }
    }
    snprintf(clang, sizeof(clang), "%s", cfg->clang_bin);
    if (strchr(clang, '/') == NULL)
    {
        // It is on PATH, and the record has the file's hash.
        char* av[] = { "/bin/sh", "-c", "command -v \"$1\" | tr -d '\\n'", "sh", (char*)cfg->clang_bin, NULL };
        ok = ok && wf_capture(cfg, av, NULL, 0u, clang, sizeof(clang));
    }
    const uint32_t total_runs = ok ? wf_oc_split(parent) : 0u;
    pool.count = total_runs;
    ok = ok && wf_opt_pool_run(&pool, wf_oc_compile);
    // The checks below read each side's records beside its objects, so the comparison comes first and leaves all as it was.
    ok = ok && (!parent || wf_oc_same(&pool));
    if (ok)
    {
        const char* const producers[BUSTER_WF_OC_MODES] = { cfg->wf_cc_bin, cfg->wf_opt_cc_bin, clang };
        pid_t pid[BUSTER_WF_OC_MODES + 1u];
        for (uint32_t m = 0u; m < BUSTER_WF_OC_MODES; m += 1u)
        {
            snprintf(log[m], sizeof(log[m]), "%.3000s/%s.log", pool.dir, wf_oc_modes[m]);
            pid[m] = wf_oc_start(&pool, m, producers[m], log[m]);
        }
        for (uint32_t m = 0u; m < 2u; m += 1u)
        {
            wf_oc_dir(&pool, m, WF_OC_SHAPES, dir);
            snprintf(shapes[m], sizeof(shapes[m]), "%s/shapes.o", dir);
        }
        snprintf(log[BUSTER_WF_OC_MODES], sizeof(log[0]), "%.3000s/faults.log", pool.dir);
        char* av[] = { (char*)cfg->wf_objcheck_bin, "--faults", shapes[0], shapes[1], NULL };
        pid[BUSTER_WF_OC_MODES] = wf_spawn_proc(av, cfg->tmp_dir, NULL, log[BUSTER_WF_OC_MODES], log[BUSTER_WF_OC_MODES], NULL, 0u, 60u);
        for (uint32_t m = 0u; m <= BUSTER_WF_OC_MODES; m += 1u)
        {
            char what[64];
            snprintf(what, sizeof(what), "objcheck %s", m < BUSTER_WF_OC_MODES ? wf_oc_modes[m] : "faults");
            ok = wf_oc_wait(pid[m], what, log[m]) && ok;
        }
        ok = ok && wf_oc_join(&pool, total_runs);
        ok = ok && (parent || wf_oc_check_debug_corpora(&pool, total_runs));
    }
    wf_opt_pool_close(&pool);
    for (uint32_t i = 0u; i < wf_oc_count; i += 1u)
    {
        free(wf_oc_units[i].source);
    }
    return ok;
}
