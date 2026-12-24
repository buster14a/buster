// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The gate of wf_objcheck (#5837), which wf_gates.c includes: both paths' objects for SQLite, Lua, musl, c-testsuite, RAD's
// raddbg_main.c and the value fixtures, and clang -O0's for Lua and c-testsuite, are well formed but for what
// tests/wavefront/objcheck/expected.tsv lists, and the checker rejects every fault seeded in shapes.c's objects. buster-wf-opt
// also writes its own record of each object (#6014), and the two records of an object must have its hash and count the same
// functions. With --parent-cc and --parent-opt the drivers of another revision compile the same units, and their objects must
// be the same bytes (#6269).

// ---------------------------------------------------------------------------
// Gate 10: the objects (#5837)
// ---------------------------------------------------------------------------

#define BUSTER_WF_OC_UNITS 4096u
#define BUSTER_WF_OC_CHUNK 32u
#define BUSTER_WF_OC_MODES 3u
// The other revision's two modes stand behind this tree's and clang's, in the order of this tree's.
#define BUSTER_WF_OC_PARENT 3u
#define BUSTER_WF_OC_LEVELS 2u
#define BUSTER_WF_OC_ALL_MODES (BUSTER_WF_OC_PARENT + BUSTER_WF_OC_LEVELS)

enum WfOcGroup
{
    WF_OC_SHAPES,
    WF_OC_VALUES,
    WF_OC_STRICT, // asm_ident.c, whose identifier is GNU C's keyword
    WF_OC_CTEST,
    WF_OC_LUA,
    WF_OC_SQLITE,
    WF_OC_MUSL,
    WF_OC_RAD,
    WF_OC_GROUPS,
};
static const char* const wf_oc_groups[WF_OC_GROUPS] = { "shapes", "values", "values_c17", "ctest", "lua", "sqlite", "musl", "rad" };
static const char* const wf_oc_modes[BUSTER_WF_OC_ALL_MODES] = { "O0", "O2", "clang-O0", "parent-O0", "parent-O2" };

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
    snprintf(out, PATH_MAX, "%.3000s/%s/%s", pool->dir, wf_oc_modes[mode], wf_oc_groups[group]);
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

// Whether NAME, a C file of tests/wavefront/values, is not a unit for this gate: a harness, which clang compiles, a part
// that unity.c includes, or asm_ident.c, which has a group of its own.
static bool wf_oc_is_no_unit(const char* name)
{
    static const char* const parts[4] = { "unity_a.c", "unity_b.c", "unity_c.c", "asm_ident.c" };
    const size_t n = strlen(name);
    bool found = n > 7u && strcmp(name + n - 7u, "_main.c") == 0;
    for (uint32_t i = 0u; i < 4u; i += 1u)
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

// The file that buster-wf-opt leaves run ITEM's records in.
static void wf_oc_run_record(const WfOptPool* pool, uint32_t item, char out[PATH_MAX])
{
    snprintf(out, PATH_MAX, "%.3000s/%s/%u.jsonl", pool->dir, wf_oc_modes[wf_oc_runs[item].mode], item);
}

// Adds the flags that GROUP's units need to AV, from K on. DIRS has the texts made for them. Returns the count.
static uint32_t wf_oc_flags(const WfGateCfg* cfg, enum WfOcGroup group, char** av, uint32_t k, char dirs[7][PATH_MAX])
{
    static const char* const lua[3] = { "-std=gnu99", "-DLUA_COMPAT_5_3", "-DLUA_USE_LINUX" };
    static const char* const musl_flags[4] = { "-std=c99", "-nostdinc", "-ffreestanding", "-D_XOPEN_SOURCE=700" };
    static const char* const musl_dirs[7] = {
        "libc/musl/arch/x86_64", "libc/musl/arch/generic", "musl-generated/obj/src/internal", "libc/musl/src/include",
        "libc/musl/src/internal", "musl-generated/obj/include", "libc/musl/include",
    };
    if (group == WF_OC_RAD)
    {
        av[k++] = "-mcx16";
        k = wf_rad_args(cfg, av, k, "", "") - 3u; // without the unit and its object
    }
    for (uint32_t i = 0u; i < 3u && group == WF_OC_LUA; i += 1u)
    {
        av[k++] = (char*)lua[i];
    }
    for (uint32_t i = 0u; i < 4u && group == WF_OC_MUSL; i += 1u)
    {
        av[k++] = (char*)musl_flags[i];
    }
    for (uint32_t i = 0u; i < 7u && group == WF_OC_MUSL; i += 1u)
    {
        snprintf(dirs[i], PATH_MAX, "-I%.3000s/%s", cfg->corpus, musl_dirs[i]);
        av[k++] = dirs[i];
    }
    if (group == WF_OC_STRICT)
    {
        av[k++] = "-std=c17";
    }
    if (group == WF_OC_SQLITE)
    {
        snprintf(dirs[0], PATH_MAX, "-I%.3000s/sqlite", cfg->corpus);
        av[k++] = dirs[0];
        av[k++] = "-DSQLITE_THREADSAFE=0";
    }
    return k;
}

static bool wf_oc_compile(const WfOptPool* pool, uint32_t item)
{
    const WfGateCfg* const cfg = pool->cfg;
    const WfOcRun* const r = &wf_oc_runs[item];
    const WfOcUnit* const u = &wf_oc_units[r->first];
    char inc[7][PATH_MAX];
    char dir[PATH_MAX], log[PATH_MAX], object[PATH_MAX + 256], name[256], record[PATH_MAX], verify[PATH_MAX + 32];
    char* av[96];
    uint32_t k = 0u;
    wf_oc_dir(pool, r->mode, u->group, dir);
    snprintf(log, sizeof(log), "%s/objcheck.log", cfg->tmp_dir); // the worker's own: wf_opt_pool_run gives it another tmp_dir
    const bool parent = r->mode >= BUSTER_WF_OC_PARENT;
    const bool optimizing = r->mode == 1u || r->mode == BUSTER_WF_OC_PARENT + 1u;
    av[k++] = (char*)(r->mode == 2u ? cfg->clang_bin : optimizing ? (parent ? cfg->parent_opt_bin : cfg->wf_opt_cc_bin) : parent ? cfg->parent_cc_bin : cfg->wf_cc_bin);
    av[k++] = "-w";
    av[k++] = "-c";
    av[k++] = optimizing ? "-O2" : "-O0";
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
    k = wf_oc_flags(cfg, u->group, av, k, inc);
    for (uint32_t i = 0u; i < r->count; i += 1u)
    {
        av[k++] = wf_oc_units[r->first + i].source;
    }
    if (u->group == WF_OC_RAD)
    {
        wf_oc_object(u->source, name);
        snprintf(object, sizeof(object), "%s/%s", dir, name);
        av[k++] = "-o";
        av[k++] = object;
    }
    av[k] = NULL;
    const bool ok = wf_run_proc(av, u->group == WF_OC_RAD ? cfg->rad_build : dir, NULL, log, log, NULL, 0u, 240u) == 0;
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
    snprintf(expect, sizeof(expect), "%s/tests/wavefront/objcheck/expected.tsv", cfg->repo);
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
    char* av[] = {
        (char*)cfg->wf_objcheck_bin, "--jobs", jobs, "--mode", (char*)wf_oc_modes[mode], "--producer", (char*)producer, "--expect", expect, "--record", record, at, NULL,
    };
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

// Whether MADE, buster-wf-opt's records, and SEEN, wf_objcheck's, are one of each -O2 unit, in the units' order: the lists are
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
            snprintf(place, sizeof(place), "%s/%s/%s", wf_oc_modes[1], wf_oc_groups[wf_oc_units[i].group], name);
            if (at >= made_count || !wf_oc_ends(made[at].object, name))
            {
                snprintf(why, 512u, "%s has no record from buster-wf-opt in its place", place);
            }
            else if (at >= seen_count || !wf_oc_ends(seen[at].object, place))
            {
                snprintf(why, 512u, "%s has no record from wf_objcheck in its place", place);
            }
            else if (strcmp(made[at].hash, seen[at].hash) != 0 || strlen(made[at].hash) != 64u || made[at].functions != seen[at].functions)
            {
                snprintf(why, 512u, "%s: buster-wf-opt's record has %s and %u functions, wf_objcheck's %s and %u", place, made[at].hash, made[at].functions,
                         seen[at].hash, seen[at].functions);
            }
            else if (!made[at].sound)
            {
                snprintf(why, 512u, "%s: buster-wf-opt's record is no pass that accounts for its %u functions", place, made[at].functions);
            }
            at += 1u;
        }
    }
    if (why[0] == '\0' && (made_count != at || seen_count != at))
    {
        snprintf(why, 512u, "%u -O2 objects have %u records from buster-wf-opt and %u from wf_objcheck", at, made_count, seen_count);
    }
    return why[0] == '\0';
}

// Whether wf_oc_rows_fit misses a record, with COUNT of them that fit: each one in turn is replaced by a copy of the next one,
// in buster-wf-opt's list and in wf_objcheck's.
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

// Joins the records of the RUNS runs' -O2 objects, which buster-wf-opt wrote, with wf_objcheck's.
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
        printf("  [objcheck] buster-wf-opt --opt-verify=FILE (#6014): %u objects have its record and wf_objcheck's, with one hash and one count of functions; %u of %u "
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

// Whether the units are the whole inventory, each once: the pinned corpora's counts, and every value fixture that
// the values suite lists (wf_vl_units). A file of that directory that isn't a unit is one of
// wf_oc_is_no_unit's. WHY says what is wrong.
static bool wf_oc_reconcile(char why[256])
{
    // Lua's 33 units of its link and luac.c; musl's are wf_collect_musl_files', by name.
    static const uint32_t pinned[WF_OC_GROUPS] = {
        [WF_OC_SHAPES] = 1u, [WF_OC_STRICT] = 1u, [WF_OC_CTEST] = 220u, [WF_OC_LUA] = 34u, [WF_OC_SQLITE] = 1u, [WF_OC_MUSL] = 1336u, [WF_OC_RAD] = 1u,
    };
    why[0] = '\0';
    for (uint32_t g = 0u; g < WF_OC_GROUPS; g += 1u)
    {
        const uint32_t have = wf_oc_units_of((enum WfOcGroup)g, NULL);
        if (g != WF_OC_VALUES && have != pinned[g])
        {
            snprintf(why, 256u, "%s has %u units and not %u", wf_oc_groups[g], have, pinned[g]);
        }
    }
    // Two units of one name would have one object.
    for (uint32_t i = 0u; i < wf_oc_count; i += 1u)
    {
        const char* const name = strrchr(wf_oc_units[i].source, '/') + 1;
        if (wf_oc_units_of(wf_oc_units[i].group, name) != 1u)
        {
            snprintf(why, 256u, "%s has %.100s more than once", wf_oc_groups[wf_oc_units[i].group], name);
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

// Adds every group's units, the largest first, so that no worker ends with one of them.
static bool wf_oc_collect(const WfGateCfg* cfg)
{
    char path[PATH_MAX + 64], why[256];
    char* musl[2048];
    wf_oc_count = 0u;
    wf_oc_add("../src/raddbg/raddbg_main.c", WF_OC_RAD, 3u);
    snprintf(path, sizeof(path), "%s/sqlite/sqlite3.c", cfg->corpus);
    wf_oc_add(path, WF_OC_SQLITE, 3u);
    snprintf(path, sizeof(path), "%s/tests/wavefront/objcheck", cfg->repo);
    wf_oc_add_dir(path, WF_OC_SHAPES, 7u);
    snprintf(path, sizeof(path), "%s/tests/wavefront/values", cfg->repo);
    wf_oc_add_dir(path, WF_OC_VALUES, 3u);
    snprintf(path, sizeof(path), "%s/tests/wavefront/values/asm_ident.c", cfg->repo);
    wf_oc_add(path, WF_OC_STRICT, 3u);
    wf_oc_add_dir(cfg->ctest, WF_OC_CTEST, 7u);
    wf_oc_add_dir(cfg->lua_src, WF_OC_LUA, 7u);
    const uint32_t count = wf_collect_musl_files(cfg->corpus, musl, 2048u);
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        wf_oc_add(musl[i], WF_OC_MUSL, 3u);
        free(musl[i]);
    }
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
                snprintf(paths[0], sizeof(paths[0]), "%s/%s", dirs[0], name);
                snprintf(paths[1], sizeof(paths[1]), "%s/%s", dirs[1], name);
                const bool there = wf_path_exists(paths[0]) && wf_path_exists(paths[1]);
                const bool same = there && wf_files_equal(paths[0], paths[1]);
                if (!same && !quiet && wrong < 10u)
                {
                    fprintf(stderr, "[objcheck] FAIL: %s/%s/%s %s the other revision's\n", wf_oc_modes[level], wf_oc_groups[g], name, there ? "isn't" : "is missing, or");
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

// Whether wf_oc_same_level finds what is wrong with one of the other revision's objects: a changed byte, a missing object, and
// one that no unit has.
static bool wf_oc_same_control(const WfOptPool* pool, uint32_t level)
{
    char dir[PATH_MAX], object[PATH_MAX + 32], elsewhere[PATH_MAX + 32], another[PATH_MAX + 32];
    uint32_t compared = 0u;
    wf_oc_dir(pool, BUSTER_WF_OC_PARENT + level, WF_OC_SHAPES, dir);
    snprintf(object, sizeof(object), "%s/shapes.o", dir);
    snprintf(another, sizeof(another), "%s/another.o", dir);
    snprintf(elsewhere, sizeof(elsewhere), "%.3000s/kept.o", pool->dir);
    bool ok = wf_copy_file(object, elsewhere);
    FILE* const fp = fopen(object, "r+b");
    const int first = fp != NULL ? fgetc(fp) : EOF;
    ok = ok && first != EOF && fseek(fp, 100L, SEEK_SET) == 0;
    const int byte = ok ? fgetc(fp) : EOF;
    ok = ok && byte != EOF && fseek(fp, 100L, SEEK_SET) == 0 && fputc(byte ^ 1, fp) != EOF;
    ok = (fp == NULL || fclose(fp) == 0) && ok;
    ok = ok && !wf_oc_same_level(pool, level, true, &compared);
    ok = ok && unlink(object) == 0 && !wf_oc_same_level(pool, level, true, &compared);
    ok = ok && wf_copy_file(elsewhere, object) && wf_oc_same_level(pool, level, true, &compared);
    ok = ok && wf_copy_file(elsewhere, another) && !wf_oc_same_level(pool, level, true, &compared) && unlink(another) == 0;
    if (!ok)
    {
        fprintf(stderr, "[objcheck] FAIL: the comparison with the other revision's objects misses a changed byte, a missing object or one too many at %s\n", wf_oc_modes[level]);
    }
    return ok;
}

// The objects of both revisions' drivers, at both levels.
static bool wf_oc_same(const WfOptPool* pool)
{
    uint32_t compared[BUSTER_WF_OC_LEVELS] = { 0u };
    bool ok = true;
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
        printf("  [objcheck] the other revision's drivers give the same objects, byte for byte: %u at -O0 and %u at -O2; a changed byte, a missing object and one too many "
               "are rejected PASS\n",
               compared[0], compared[1]);
    }
    return ok;
}

static bool wf_gate_objcheck(const WfGateCfg* cfg)
{
    WfOptPool pool;
    char clang[PATH_MAX], dir[PATH_MAX], log[BUSTER_WF_OC_MODES + 1u][PATH_MAX], shapes[2][PATH_MAX + 16];
    const bool parent = cfg->parent_cc_bin[0] != '\0';
    bool ok = wf_opt_pool_open(&pool, cfg, "objcheck") && wf_build_wait(cfg, 19u) && wf_oc_collect(cfg);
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
    pool.count = ok ? wf_oc_split(parent) : 0u;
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
        ok = ok && wf_oc_join(&pool, pool.count);
    }
    wf_opt_pool_close(&pool);
    for (uint32_t i = 0u; i < wf_oc_count; i += 1u)
    {
        free(wf_oc_units[i].source);
    }
    return ok;
}
