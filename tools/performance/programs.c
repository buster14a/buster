/* Generated-program qualification joins verified semantic/layout evidence and
 * deterministic code-quality deltas to the existing paired runtime reader.
 * Evidence is data: no command, source, executable or pathname in it is run.
 * Layout: plan and resource checks; ELF witnesses; case and portfolio reports;
 * public-command fixtures. SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 */
#define BUSTER_PAIRED_ENTRY buster_paired_cli
#include "paired.c"
#include "elf.c"
#include <dirent.h>
#include <signal.h>
#include <sys/wait.h>

#define BUSTER_PROGRAM_CASES 7u
#define BUSTER_PROGRAM_LAYOUTS 4u
#define BUSTER_PROGRAM_OBJECTS 128u
#define BUSTER_PROGRAM_METRICS 8u

static const char *const programs_cases[BUSTER_PROGRAM_CASES] = {
    "scalar",
    "vector",
    "branches",
    "calls",
    "helpers",
    "lua",
    "sqlite"
};
static const char *const programs_layouts[BUSTER_PROGRAM_LAYOUTS] = {
    "forward",
    "reverse",
    "middle",
    "middle-reverse"
};
static const char *const programs_metrics[BUSTER_PROGRAM_METRICS] = {
    "text_bytes",
    "frame_bytes",
    "spill_stores",
    "spill_loads",
    "call_stores",
    "call_loads",
    "helper_calls",
    "generated_text_bytes"
};

typedef struct ProgramPlan ProgramPlan;
struct ProgramPlan
{
    PerfJson json;
    char digest[65];
    uint64_t runtime_ppm;
    uint64_t text_ppm;
    uint64_t helper_budget;
};

typedef struct ProgramQuality ProgramQuality;
struct ProgramQuality
{
    uint64_t value[PAIRED_ROLES][BUSTER_PROGRAM_METRICS];
    bool available[PAIRED_ROLES][BUSTER_PROGRAM_METRICS];
    uint64_t compile_ns[PAIRED_ROLES];
    bool compile_available[PAIRED_ROLES];
    PairStatus status;
    bool forced_helper;
};

static bool programs_kind(const PerfJson *json, uint32_t node, PerfJsonKind kind)
{
    bool result = node < json->node_count && json->nodes[node].kind == kind;
    return result;
}

static bool programs_unsigned(const PerfJson *json, uint32_t node, uint64_t *value)
{
    bool result = (programs_kind(json, node, PERF_JSON_NUMBER) || programs_kind(json, node, PERF_JSON_STRING)) && perf_uint64(perf_json_text(json, node), value);
    return result;
}

static bool programs_optional(const PerfJson *json, uint32_t node, uint64_t *value, bool *available)
{
    *available = !programs_kind(json, node, PERF_JSON_NULL);
    bool result = node < json->node_count && (!*available || programs_unsigned(json, node, value));
    return result;
}

static bool programs_digest(const PerfJson *json, uint32_t node, size_t length)
{
    bool result = programs_kind(json, node, PERF_JSON_STRING) && paired_hex(perf_json_text(json, node), length);
    return result;
}

static uint32_t programs_item(const PerfJson *json, uint32_t array, size_t index)
{
    uint32_t result = perf_json_first(json, array);
    for (size_t i = 0; result != UINT32_MAX && i < index; ++i)
    {
        result = perf_json_after(json, array, result);
    }
    return result;
}

static bool programs_field_equal(const PerfJson *a, uint32_t x, const PerfJson *b, uint32_t y, const char *field)
{
    uint32_t left = perf_json_find(a, x, field);
    uint32_t right = perf_json_find(b, y, field);
    bool result = left < a->node_count && right < b->node_count && a->nodes[left].kind == b->nodes[right].kind && perf_bytes_equal(perf_json_text(a, left), perf_json_text(b, right));
    return result;
}

static void programs_string(FILE *out, PerfBytes value)
{
    PerfBuffer quoted = {0};
    if (perf_json_quote(&quoted, value))
    {
        fwrite(quoted.data, 1, quoted.size, out);
    }
    else
    {
        fputs("null", out);
    }
    free(quoted.data);
}

static bool programs_plan(const char *path, ProgramPlan *plan)
{
    bool valid = paired_load_json(path, &plan->json, plan->digest);
    const PerfJson *json = &plan->json;
    valid = valid && perf_json_is(json, perf_json_find(json, 0, "version"), "1") && perf_json_is(json, perf_json_find(json, 0, "portfolio"), "generated-programs-v1");
    const char *counts[] = {
        "warmups",
        "copies",
        "sessions"
    };
    for (size_t i = 0; valid && i < sizeof(counts) / sizeof(*counts); ++i)
    {
        valid = perf_json_is(json, perf_json_find(json, 0, counts[i]), "1");
    }
    valid = valid && programs_unsigned(json, perf_json_find(json, 0, "runtime_budget_ppm"), &plan->runtime_ppm) && plan->runtime_ppm > 0 && plan->runtime_ppm <= 1000000 && programs_unsigned(json, perf_json_find(json, 0, "text_budget_ppm"), &plan->text_ppm) && plan->text_ppm <= 1000000 && programs_unsigned(json, perf_json_find(json, 0, "helper_call_budget"), &plan->helper_budget);
    uint32_t cases = perf_json_find(json, 0, "cases");
    valid = valid && programs_kind(json, cases, PERF_JSON_ARRAY) && perf_json_count(json, cases) == BUSTER_PROGRAM_CASES;
    for (size_t i = 0; valid && i < BUSTER_PROGRAM_CASES; ++i)
    {
        uint32_t item = programs_item(json, cases, i);
        uint32_t layouts = perf_json_find(json, item, "layouts");
        uint32_t excluded = perf_json_find(json, item, "excluded_text_objects");
        size_t count = i == 6 ? 1 : BUSTER_PROGRAM_LAYOUTS;
        valid = perf_json_is(json, perf_json_find(json, item, "id"), programs_cases[i]) && programs_kind(json, layouts, PERF_JSON_ARRAY) && perf_json_count(json, layouts) == count;
        valid = valid && programs_kind(json, excluded, PERF_JSON_ARRAY) && perf_json_count(json, excluded) == (i < 5 ? 2u : 1u) && perf_json_is(json, programs_item(json, excluded, 0), i == 5 ? "padding.o" : "driver.o") && (i >= 5 || perf_json_is(json, programs_item(json, excluded, 1), "padding.o"));
        for (size_t j = 0; valid && j < count; ++j)
        {
            valid = perf_json_is(json, programs_item(json, layouts, j), i == 6 ? "fixed" : programs_layouts[j]);
        }
    }
    uint32_t profiles = perf_json_find(json, 0, "profiles");
    const char *names[] = {
        "targeted",
        "nightly"
    };
    for (size_t i = 0; valid && i < 2; ++i)
    {
        uint32_t profile = perf_json_find(json, profiles, names[i]);
        uint32_t selected = perf_json_find(json, profile, "cases");
        const size_t count = i == 0 ? 5 : BUSTER_PROGRAM_CASES;
        uint64_t rounds = 0;
        uint64_t budget = 0;
        valid = programs_kind(json, selected, PERF_JSON_ARRAY) && perf_json_count(json, selected) == count && programs_unsigned(json, perf_json_find(json, profile, "rounds"), &rounds) && rounds == (i == 0 ? 3u : 5u) && programs_unsigned(json, perf_json_find(json, profile, "budget_ms"), &budget) && budget > 0 && budget <= (i == 0 ? 120000u : 600000u);
        for (size_t j = 0; valid && j < count; ++j)
        {
            valid = perf_json_is(json, programs_item(json, selected, j), programs_cases[j]);
        }
    }
    return valid;
}

static bool programs_resource_path(const PerfDataset *dataset, const PerfResource *resource, char path[4096])
{
    const PerfJson *json = &dataset->document;
    uint32_t member = resource == NULL ? UINT32_MAX : perf_json_find(json, resource->definition, "path");
    const char *root = dataset->root;
    if (resource != NULL && member == UINT32_MAX)
    {
        member = perf_json_find(json, perf_json_find(json, resource->definition, "source"), "path");
        root = dataset->evidence_root;
    }
    PerfBytes relative = perf_json_text(json, member);
    bool valid = root != NULL && perf_resource_path(relative) && relative.size < 4096;
    int size = valid ? snprintf(path, 4096, "%s/%.*s", root, (int)relative.size, relative.data) : -1;
    valid = valid && size > 0 && size < 4096;
    return valid;
}

static bool programs_elf_resource(PerfDataset *dataset, PerfBytes id, ProfileElf *elf)
{
    PerfResource *resource = perf_resource_find(dataset, id);
    char path[4096];
    bool valid = programs_resource_path(dataset, resource, path) && profile_elf_load(path, elf);
    if (valid)
    {
        valid = perf_json_is(&dataset->document, perf_json_find(&dataset->document, resource->definition, "sha256"), elf->sha256);
    }
    return valid;
}

static bool programs_symbol(const ProfileElf *elf, PerfBytes name, uint64_t *address)
{
    bool found = false;
    bool valid = true;
    for (size_t i = 0; valid && i < elf->symbol_count; ++i)
    {
        const ProfileElfSymbol *symbol = &elf->symbols[i];
        if (perf_bytes_equal(symbol->name, name))
        {
            valid = !found || *address == symbol->address;
            *address = symbol->address;
            found = true;
        }
    }
    bool executable = false;
    for (uint32_t i = 0; valid && found && i < elf->header.e_phnum && !executable; ++i)
    {
        Elf64_Phdr program;
        memcpy(&program, elf->bytes.data + elf->header.e_phoff + (uint64_t)i * sizeof(program), sizeof(program));
        if (program.p_type == PT_LOAD && (program.p_flags & PF_X) != 0 && *address >= program.p_vaddr && *address - program.p_vaddr < program.p_filesz)
        {
            uint64_t offset = *address - program.p_vaddr;
            uint64_t actual = 0;
            uint64_t bias = 0;
            executable = offset <= UINT64_MAX - program.p_offset && profile_elf_pc(elf, program.p_offset + offset, &actual, &bias) && actual == *address && profile_elf_symbol(elf, actual) != NULL;
        }
    }
    valid = valid && found && executable;
    return valid;
}

static bool programs_object_size(PerfBytes bytes, uint64_t *total)
{
    Elf64_Ehdr header;
    bool valid = bytes.size >= sizeof(header);
    if (valid)
    {
        memcpy(&header, bytes.data, sizeof(header));
        valid = memcmp(header.e_ident, ELFMAG, SELFMAG) == 0 && header.e_ident[EI_CLASS] == ELFCLASS64 && header.e_ident[EI_DATA] == ELFDATA2LSB && header.e_type == ET_REL && header.e_machine == EM_X86_64 && header.e_shnum > 0 && header.e_shnum <= BUSTER_PERF_FIELD_LIMIT && header.e_shentsize == sizeof(Elf64_Shdr) && perf_range(bytes, header.e_shoff, (uint64_t)header.e_shnum * sizeof(Elf64_Shdr));
    }
    for (uint32_t i = 0; valid && i < header.e_shnum; ++i)
    {
        Elf64_Shdr section;
        memcpy(&section, bytes.data + header.e_shoff + (uint64_t)i * sizeof(section), sizeof(section));
        valid = section.sh_type == SHT_NOBITS || perf_range(bytes, section.sh_offset, section.sh_size);
        if (valid && (section.sh_flags & SHF_EXECINSTR) != 0)
        {
            valid = section.sh_type != SHT_NOBITS && section.sh_size <= UINT64_MAX - *total;
            if (valid)
            {
                *total += section.sh_size;
            }
        }
    }
    return valid;
}

static bool programs_excluded(const ProgramPlan *plan, size_t case_index, PerfBytes name)
{
    uint32_t cases = perf_json_find(&plan->json, 0, "cases");
    uint32_t excluded = perf_json_find(&plan->json, programs_item(&plan->json, cases, case_index), "excluded_text_objects");
    bool result = false;
    for (uint32_t item = perf_json_first(&plan->json, excluded); item != UINT32_MAX; item = perf_json_after(&plan->json, excluded, item))
    {
        result = result || perf_bytes_equal(perf_json_text(&plan->json, item), name);
    }
    return result;
}

static bool programs_objects(const ProgramPlan *plan, size_t case_index, PerfDataset *dataset, uint32_t role, uint32_t oracle, uint64_t *text, uint64_t *generated, uint32_t *objects)
{
    const PerfJson *json = &dataset->document;
    *objects = perf_json_find(json, role, "objects");
    size_t count = perf_json_count(json, *objects);
    uint32_t oracle_objects = perf_json_find(json, oracle, "objects");
    size_t excluded_count = 0;
    bool valid = programs_kind(json, *objects, PERF_JSON_ARRAY) && count > 0 && count <= BUSTER_PROGRAM_OBJECTS && programs_kind(json, oracle_objects, PERF_JSON_ARRAY) && perf_json_count(json, oracle_objects) == count;
    for (uint32_t o = perf_json_first(json, *objects); valid && o != UINT32_MAX; o = perf_json_after(json, *objects, o))
    {
        PerfBytes name = paired_field(json, o, "name");
        PerfResource *resource = perf_resource_find(dataset, paired_field(json, o, "resource"));
        uint64_t bytes = 0;
        valid = perf_resource_path(name) && resource != NULL && programs_object_size(perf_buffer_bytes(&resource->bytes), &bytes) && bytes <= UINT64_MAX - *text;
        if (valid)
        {
            *text += bytes;
        }
        bool excluded = programs_excluded(plan, case_index, name);
        excluded_count += excluded;
        if (valid && !excluded)
        {
            valid = bytes <= UINT64_MAX - *generated;
            *generated += valid ? bytes : 0;
        }
        unsigned matched = 0;
        for (uint32_t reference = perf_json_first(json, oracle_objects); valid && reference != UINT32_MAX; reference = perf_json_after(json, oracle_objects, reference))
        {
            if (perf_bytes_equal(name, paired_field(json, reference, "name")))
            {
                ++matched;
                PerfResource *original = perf_resource_find(dataset, paired_field(json, reference, "resource"));
                valid = original != NULL && (!excluded || perf_bytes_equal(perf_buffer_bytes(&resource->bytes), perf_buffer_bytes(&original->bytes)));
            }
        }
        valid = valid && matched == 1;
        for (uint32_t prior = perf_json_first(json, *objects); valid && prior != o; prior = perf_json_after(json, *objects, prior))
        {
            valid = !perf_bytes_equal(name, paired_field(json, prior, "name"));
        }
    }
    valid = valid && excluded_count == (case_index < 5 ? 2u : 1u);
    return valid;
}

static bool programs_order(const PerfJson *json, uint32_t order, uint32_t objects, uint32_t reference)
{
    bool valid = programs_kind(json, order, PERF_JSON_ARRAY) && perf_json_count(json, order) == perf_json_count(json, objects) && (reference == UINT32_MAX || perf_json_count(json, reference) == perf_json_count(json, order));
    size_t index = 0;
    for (uint32_t item = perf_json_first(json, order); valid && item != UINT32_MAX; item = perf_json_after(json, order, item))
    {
        PerfBytes name = perf_json_text(json, item);
        bool found = false;
        for (uint32_t object = perf_json_first(json, objects); object != UINT32_MAX; object = perf_json_after(json, objects, object))
        {
            found = found || perf_bytes_equal(name, paired_field(json, object, "name"));
        }
        valid = found && (reference == UINT32_MAX || perf_bytes_equal(name, perf_json_text(json, programs_item(json, reference, index))));
        for (uint32_t prior = perf_json_first(json, order); valid && prior != item; prior = perf_json_after(json, order, prior))
        {
            valid = !perf_bytes_equal(name, perf_json_text(json, prior));
        }
        ++index;
    }
    return valid;
}

static bool programs_case_plan(const ProgramPlan *portfolio, uint32_t profile, size_t c, const PairPlan *pair)
{
    const PerfJson *json = &portfolio->json;
    uint32_t cases = perf_json_find(json, 0, "cases");
    uint32_t layouts = perf_json_find(json, programs_item(json, cases, c), "layouts");
    uint64_t rounds = 0;
    bool valid = programs_unsigned(json, perf_json_find(json, profile, "rounds"), &rounds) && pair->rounds == rounds && pair->warmups == 1 && pair->sessions == 1 && pair->copies == 1 && pair->layout_unit && pair->block_rounds == 1 && pair->layouts == perf_json_count(json, layouts) && pair->primary_count == 1 && pair->included[0] && pair->primary[0] && pair->budget[0] == (double)portfolio->runtime_ppm / 1000000.0 && perf_json_is(&pair->json, perf_json_find(&pair->json, 0, "case"), programs_cases[c]);
    uint32_t actual = perf_json_find(&pair->json, 0, "layouts");
    for (size_t i = 0; valid && i < pair->layouts; ++i)
    {
        valid = perf_bytes_equal(perf_json_text(json, programs_item(json, layouts, i)), perf_json_text(&pair->json, programs_item(&pair->json, actual, i)));
    }
    return valid;
}

static bool programs_quality(const ProgramPlan *plan, const PerfJson *portfolio, size_t case_index, PairPlan *pair, PairReport *report, ProgramQuality *quality)
{
    PerfDataset *dataset = &report->dataset;
    const PerfJson *json = &dataset->document;
    uint32_t extension = perf_json_find(json, perf_json_find(json, 0, "extensions"), "program_quality");
    uint32_t roles = perf_json_find(json, extension, "roles");
    uint32_t paired = report->identity;
    uint32_t symbols = perf_json_find(json, extension, "layout_symbols");
    uint32_t oracle = perf_json_find(json, extension, "oracle");
    bool synthetic = perf_json_is(portfolio, perf_json_find(portfolio, 0, "synthetic_degradation"), "true");
    bool fixture = perf_json_is(json, perf_json_find(json, 0, "kind"), "synthetic_example");
    bool valid = perf_json_is(json, perf_json_find(json, extension, "version"), "1") && perf_json_is(json, perf_json_find(json, extension, "portfolio"), "generated-programs-v1") && perf_json_is(json, perf_json_find(json, extension, "case"), programs_cases[case_index]) && programs_field_equal(json, extension, portfolio, 0, "synthetic_degradation") && programs_digest(json, perf_json_find(json, extension, "workload"), 64) && programs_digest(json, perf_json_find(json, extension, "configuration"), 64) && programs_kind(json, symbols, PERF_JSON_ARRAY) && perf_json_count(json, symbols) == 2;
    const char *kernel = case_index == 5 ? "luaV_execute" : case_index == 6 ? "sqlite3_step" : "program_kernel";
    valid = valid && perf_bytes_equal(paired_field(json, extension, "workload"), paired_field(json, paired, "corpus")) && perf_bytes_equal(paired_field(json, extension, "configuration"), paired_field(json, paired, "recipe"));
    valid = valid && perf_json_is(json, programs_item(json, symbols, 0), "main") && perf_json_is(json, programs_item(json, symbols, 1), kernel) && perf_json_is(json, perf_json_find(json, oracle, "compiler"), "clang") && programs_digest(json, perf_json_find(json, oracle, "compiler_sha256"), 64) && perf_json_is(json, perf_json_find(json, oracle, "exit_status"), "0");
    ProfileElf oracle_elf = {0};
    valid = valid && programs_elf_resource(dataset, paired_field(json, oracle, "binary"), &oracle_elf);
    profile_elf_free(&oracle_elf);
    PerfResource *oracle_output = perf_resource_find(dataset, paired_field(json, oracle, "output"));
    uint32_t override = perf_json_find(json, extension, "candidate_override");
    valid = valid && oracle_output != NULL && oracle_output->bytes.size > 0 && (synthetic && case_index == 4 ? perf_json_is(json, override, "--helper-forms=atomic-access") : programs_kind(json, override, PERF_JSON_NULL));
    uint32_t reference_order[BUSTER_PROGRAM_LAYOUTS] = {UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX};
    for (size_t side = 0; valid && side < PAIRED_ROLES; ++side)
    {
        uint32_t role = perf_json_find(json, roles, paired_roles[side]);
        uint32_t pair_role = perf_json_find(json, paired, paired_roles[side]);
        uint32_t values = perf_json_find(json, role, "quality");
        uint32_t layouts = perf_json_find(json, role, "layouts");
        uint32_t bins = perf_json_find(json, pair_role, "binaries");
        uint32_t source = perf_json_find(portfolio, 0, side == 1 ? "candidate" : "base");
        valid = programs_kind(json, role, PERF_JSON_OBJECT) && programs_field_equal(json, role, json, extension, "workload") && programs_field_equal(json, role, json, extension, "configuration") && programs_field_equal(json, role, json, pair_role, "source") && perf_bytes_equal(paired_field(json, role, "source"), perf_json_text(portfolio, source)) && programs_digest(json, perf_json_find(json, role, "compiler_sha256"), 64) && programs_optional(json, perf_json_find(json, role, "compile_wall_ns"), &quality->compile_ns[side], &quality->compile_available[side]) && programs_kind(json, layouts, PERF_JSON_ARRAY) && perf_json_count(json, layouts) == pair->layouts;
        valid = valid && perf_bytes_equal(paired_field(json, role, "compiler_sha256"), paired_field(portfolio, 0, side == 1 ? "candidate_compiler_sha256" : "base_compiler_sha256")) && (fixture || !programs_field_equal(json, role, json, oracle, "compiler_sha256"));
        for (size_t metric = 0; valid && metric < BUSTER_PROGRAM_METRICS; ++metric)
        {
            valid = programs_optional(json, perf_json_find(json, values, programs_metrics[metric]), &quality->value[side][metric], &quality->available[side][metric]);
        }
        uint64_t object_bytes = 0;
        uint64_t generated_bytes = 0;
        uint32_t objects = UINT32_MAX;
        valid = valid && programs_objects(plan, case_index, dataset, role, oracle, &object_bytes, &generated_bytes, &objects) && quality->available[side][0] && quality->value[side][0] > 0 && object_bytes == quality->value[side][0] && quality->available[side][7] && quality->value[side][7] > 0 && generated_bytes == quality->value[side][7];
        uint64_t differences[BUSTER_PROGRAM_LAYOUTS] = {0};
        bool negative[BUSTER_PROGRAM_LAYOUTS] = {0};
        for (size_t layout = 0; valid && layout < pair->layouts; ++layout)
        {
            uint32_t item = programs_item(json, layouts, layout);
            uint32_t order = perf_json_find(json, item, "order");
            uint32_t expected_layout = programs_item(&pair->json, perf_json_find(&pair->json, 0, "layouts"), layout);
            valid = perf_bytes_equal(paired_field(json, item, "id"), perf_json_text(&pair->json, expected_layout)) && programs_order(json, order, objects, side == 0 ? UINT32_MAX : reference_order[layout]) && perf_json_is(json, perf_json_find(json, item, "exit_status"), "0") && perf_json_is(json, perf_json_find(json, item, "oracle_exit_status"), "0");
            if (side == 0)
            {
                reference_order[layout] = order;
            }
            PerfResource *binary = perf_resource_find(dataset, paired_field(json, item, "binary"));
            PerfResource *output = perf_resource_find(dataset, paired_field(json, item, "output"));
            valid = valid && binary != NULL && output != NULL && perf_bytes_equal(paired_field(json, item, "oracle_output"), paired_field(json, oracle, "output")) && perf_bytes_equal(perf_buffer_bytes(&output->bytes), perf_buffer_bytes(&oracle_output->bytes)) && perf_bytes_equal(paired_field(json, binary->definition, "sha256"), perf_json_text(json, programs_item(json, bins, layout)));
            ProfileElf elf = {0};
            uint64_t addresses[2] = {0};
            valid = valid && programs_elf_resource(dataset, paired_field(json, item, "binary"), &elf) && programs_symbol(&elf, perf_json_text(json, programs_item(json, symbols, 0)), &addresses[0]) && programs_symbol(&elf, perf_json_text(json, programs_item(json, symbols, 1)), &addresses[1]);
            profile_elf_free(&elf);
            if (valid)
            {
                negative[layout] = addresses[1] < addresses[0];
                differences[layout] = negative[layout] ? addresses[0] - addresses[1] : addresses[1] - addresses[0];
                for (size_t prior = 0; valid && prior < layout; ++prior)
                {
                    valid = negative[layout] != negative[prior] || differences[layout] != differences[prior];
                }
            }
        }
        if (side == 2)
        {
            uint32_t base = perf_json_find(json, roles, paired_roles[0]);
            valid = valid && programs_field_equal(json, role, json, base, "compiler_sha256");
            for (size_t metric = 0; valid && metric < BUSTER_PROGRAM_METRICS; ++metric)
            {
                valid = quality->available[2][metric] == quality->available[0][metric] && (!quality->available[2][metric] || quality->value[2][metric] == quality->value[0][metric]);
            }
        }
    }
    quality->status = PAIR_PASS;
    if (valid)
    {
        unsigned __int128 base_limit = (unsigned __int128)quality->value[0][7] * (1000000 + plan->text_ppm);
        unsigned __int128 actual = (unsigned __int128)quality->value[1][7] * 1000000;
        if (actual > base_limit)
        {
            quality->status = PAIR_REGRESSION;
        }
        if (quality->available[0][6] && quality->available[1][6])
        {
            bool more = quality->value[1][6] > quality->value[0][6] && quality->value[1][6] - quality->value[0][6] > plan->helper_budget;
            quality->forced_helper = synthetic && case_index == 4 && more;
            if (more)
            {
                quality->status = PAIR_REGRESSION;
            }
        }
        else if (quality->status != PAIR_REGRESSION)
        {
            quality->status = PAIR_UNCERTAIN;
        }
    }
    return valid;
}

static void programs_quality_print(FILE *out, const ProgramPlan *plan, const ProgramQuality *quality)
{
    fprintf(out, "{\"verdict\":\"%s\",\"forced_helper_detected\":%s,\"metrics\":[", paired_status[quality->status], quality->forced_helper ? "true" : "false");
    for (size_t metric = 0; metric < BUSTER_PROGRAM_METRICS; ++metric)
    {
        fprintf(out, "%s{\"name\":\"%s\",\"role\":\"%s\",\"values\":[", metric ? "," : "", programs_metrics[metric], metric == 7 || metric == 6 ? "primary" : "diagnostic");
        for (size_t side = 0; side < PAIRED_ROLES; ++side)
        {
            fputs(side ? "," : "", out);
            if (quality->available[side][metric])
            {
                fprintf(out, "\"%llu\"", (unsigned long long)quality->value[side][metric]);
            }
            else
            {
                fputs("null", out);
            }
        }
        fputs("],\"delta\":", out);
        bool available = quality->available[0][metric] && quality->available[1][metric];
        if (available)
        {
            bool negative = quality->value[1][metric] < quality->value[0][metric];
            uint64_t delta = negative ? quality->value[0][metric] - quality->value[1][metric] : quality->value[1][metric] - quality->value[0][metric];
            fprintf(out, "\"%s%llu\"", negative ? "-" : "", (unsigned long long)delta);
        }
        else
        {
            fputs("null", out);
        }
        fputs(",\"effect_pct\":", out);
        if (available && quality->value[0][metric] != 0)
        {
            fprintf(out, "%.10Lg", 100 * ((long double)quality->value[1][metric] / quality->value[0][metric] - 1));
        }
        else
        {
            fputs("null", out);
        }
        if (metric == 7)
        {
            fprintf(out, ",\"budget_ppm\":%llu", (unsigned long long)plan->text_ppm);
        }
        else if (metric == 6)
        {
            fprintf(out, ",\"allowed_increase\":\"%llu\"", (unsigned long long)plan->helper_budget);
        }
        fprintf(out, ",\"reason\":%s}", available ? "null" : "\"counter unavailable; null is not zero\"");
    }
    fputs("]}", out);
}

static void programs_compile_print(FILE *out, const ProgramQuality *quality)
{
    const char *names[] = {
        "main_ns",
        "head_ns",
        "main_again_ns"
    };
    fputs("{", out);
    for (size_t side = 0; side < PAIRED_ROLES; ++side)
    {
        fprintf(out, "%s\"%s\":", side ? "," : "", names[side]);
        if (quality->compile_available[side])
        {
            fprintf(out, "\"%llu\"", (unsigned long long)quality->compile_ns[side]);
        }
        else
        {
            fputs("null", out);
        }
    }
    fputs(",\"verdict\":\"diagnostic_only\",\"reason\":\"One compile observation per build; main-again reuses base objects. No compiler-latency uncertainty claim.\"}", out);
}

static bool programs_runtime_print(FILE *out, PerfBytes bytes)
{
    PerfJson json = {0};
    bool valid = perf_json_parse(&json, bytes) && programs_kind(&json, 0, PERF_JSON_OBJECT);
    if (valid)
    {
        bool first = true;
        fputs("{", out);
        for (uint32_t key = perf_json_first(&json, 0); key != UINT32_MAX; key = perf_json_after(&json, 0, key))
        {
            // A standalone paired runtime may qualify while semantic, quality,
            // portfolio or synthetic-control requirements still forbid promotion.
            // This command never writes or authorizes baseline history.
            if (!perf_json_is(&json, key, "promotable"))
            {
                fputs(first ? "" : ",", out);
                paired_json_value(out, &json, key);
                fputs(":", out);
                paired_json_value(out, &json, key + 1);
                first = false;
            }
        }
        fputs(first ? "\"promotable\":false}" : ",\"promotable\":false}", out);
    }
    else
    {
        fputs("null", out);
    }
    perf_json_free(&json);
    return valid;
}

static PairStatus programs_case_report(FILE *out, const ProgramPlan *plan, uint32_t profile, const PerfJson *portfolio, size_t case_index, PerfDataset *dataset, uint32_t item, bool selected, bool identity_valid, bool *complete, bool *forced)
{
    PairStatus status = PAIR_INVALID;
    const char *reason = "invalid portfolio identity or case disposition";
    uint32_t declared = perf_json_find(portfolio, item, "status");
    fputs("{\"id\":", out);
    programs_string(out, perf_literal(programs_cases[case_index]));
    fputs(",\"declared_status\":", out);
    paired_json_value(out, portfolio, declared);
    fputs(",\"capture_reason\":", out);
    paired_json_value(out, portfolio, perf_json_find(portfolio, item, "reason"));
    PairReport runtime = {0};
    PairPlan pair = {0};
    ProgramQuality quality = {0};
    char *text = NULL;
    size_t text_size = 0;
    bool validated = false;
    if (identity_valid && !selected && perf_json_is(portfolio, declared, "not_selected"))
    {
        status = PAIR_NONE;
        reason = "outside this profile; no coverage claim";
    }
    else if (identity_valid && selected && perf_json_is(portfolio, declared, "not_measured"))
    {
        status = PAIR_NONE;
        reason = "selected case was not measured";
    }
    else if (identity_valid && selected && (perf_json_is(portfolio, declared, "unsupported") || perf_json_is(portfolio, declared, "invalid") || perf_json_is(portfolio, declared, "incomplete")))
    {
        reason = "selected case did not complete successfully";
    }
    else if (identity_valid && selected && perf_json_is(portfolio, declared, "complete"))
    {
        PerfResource *plan_resource = perf_resource_find(dataset, paired_field(portfolio, item, "plan"));
        PerfResource *manifest_resource = perf_resource_find(dataset, paired_field(portfolio, item, "manifest"));
        char plan_path[4096];
        char manifest_path[4096];
        bool valid = programs_resource_path(dataset, plan_resource, plan_path) && programs_resource_path(dataset, manifest_resource, manifest_path) && paired_plan(plan_path, &pair) && programs_case_plan(plan, profile, case_index, &pair);
        FILE *sink = valid ? open_memstream(&text, &text_size) : NULL;
        valid = valid && sink != NULL;
        if (valid)
        {
            runtime.dataset.evidence_root = dataset->evidence_root;
            paired_report(sink, &pair, manifest_path, &runtime);
            char child_digest[65];
            valid = fclose(sink) == 0 && perf_json_is(&dataset->document, perf_json_find(&dataset->document, plan_resource->definition, "sha256"), pair.digest) && perf_sha256(perf_buffer_bytes(&runtime.dataset.document.source), child_digest) && perf_json_is(&dataset->document, perf_json_find(&dataset->document, manifest_resource->definition, "sha256"), child_digest) && programs_field_equal(&dataset->document, 0, &runtime.dataset.document, 0, "kind") && runtime.status != PAIR_INVALID && runtime.status != PAIR_NONE && programs_quality(plan, portfolio, case_index, &pair, &runtime, &quality);
        }
        if (valid)
        {
            validated = true;
            *complete = true;
            *forced = quality.forced_helper;
            status = runtime.status > quality.status ? runtime.status : quality.status;
            reason = status == PAIR_REGRESSION ? "runtime or deterministic code quality exceeds the declared budget" : status == PAIR_UNCERTAIN ? "bounded evidence cannot qualify every primary metric" : "declared case complete within the runtime and code-quality budgets";
        }
        else
        {
            reason = "runtime, oracle, identity, retained objects or distinct relative layouts did not validate";
        }
    }
    fprintf(out, ",\"status\":\"%s\",\"verdict\":\"%s\",\"reason\":\"%s\",\"independent_units\":%zu,\"recorded_complete_units\":%zu,\"planned_units\":%zu,\"layout_scope\":\"%s\",\"runtime\":", validated ? "complete" : status == PAIR_NONE ? selected ? "not_measured" : "not_selected" :
        identity_valid && perf_json_is(portfolio, declared, "unsupported") ? "unsupported" :
        identity_valid && perf_json_is(portfolio, declared, "incomplete") ? "incomplete" : "invalid_incomplete", paired_status[status], reason, validated ? runtime.complete_units : 0, runtime.complete_units, case_index == 6 ? 1 : (size_t)BUSTER_PROGRAM_LAYOUTS, case_index == 6 ? "fixed-layout" : validated ? "matched-relative-layouts" : "unverified");
    if (validated)
    {
        programs_runtime_print(out, (PerfBytes){.data = (const unsigned char *)text, .size = text_size});
        fputs(",\"compile_time\":", out);
        programs_compile_print(out, &quality);
        fputs(",\"quality\":", out);
        programs_quality_print(out, plan, &quality);
        const PerfJson *json = &runtime.dataset.document;
        uint32_t extension = perf_json_find(json, perf_json_find(json, 0, "extensions"), "program_quality");
        fputs(",\"references\":{\"clang\":", out);
        paired_json_value(out, json, perf_json_find(json, extension, "oracle"));
        fputs(",\"tcc\":", out);
        paired_json_value(out, json, perf_json_find(json, extension, "tcc"));
        fputs("}", out);
    }
    else
    {
        fputs("null,\"compile_time\":null,\"quality\":null", out);
    }
    fputs("}", out);
    free(text);
    perf_json_free(&pair.json);
    perf_dataset_free(&runtime.dataset);
    return status;
}

static PairStatus programs_report(FILE *out, const ProgramPlan *plan, const char *manifest, const char *evidence_root)
{
    PerfDataset dataset = {.evidence_root = evidence_root};
    bool valid = perf_dataset_load(&dataset, manifest, "docs/performance/buster-manifest-v1.schema.json");
    PerfResource *resource = dataset.resources != NULL ? perf_resource_find(&dataset, perf_literal("portfolio")) : NULL;
    PerfJson portfolio = {0};
    bool readable = resource != NULL && perf_json_parse(&portfolio, perf_buffer_bytes(&resource->bytes));
    valid = valid && readable && perf_json_is(&portfolio, perf_json_find(&portfolio, 0, "version"), "1") && perf_json_is(&portfolio, perf_json_find(&portfolio, 0, "portfolio"), "generated-programs-v1") && perf_json_is(&portfolio, perf_json_find(&portfolio, 0, "plan_sha256"), plan->digest) && programs_digest(&portfolio, perf_json_find(&portfolio, 0, "base"), 40) && programs_digest(&portfolio, perf_json_find(&portfolio, 0, "candidate"), 40) && programs_kind(&portfolio, perf_json_find(&portfolio, 0, "synthetic_degradation"), PERF_JSON_BOOLEAN);
    uint32_t base_binary = perf_json_find(&portfolio, 0, "base_compiler_sha256");
    uint32_t candidate_binary = perf_json_find(&portfolio, 0, "candidate_compiler_sha256");
    bool binaries_identified = programs_digest(&portfolio, base_binary, 64) && programs_digest(&portfolio, candidate_binary, 64);
    bool binaries_explicit = (programs_digest(&portfolio, base_binary, 64) || programs_kind(&portfolio, base_binary, PERF_JSON_NULL)) && (programs_digest(&portfolio, candidate_binary, 64) || programs_kind(&portfolio, candidate_binary, PERF_JSON_NULL));
    valid = valid && binaries_explicit;
    uint32_t selected_profile = perf_json_find(&portfolio, 0, "profile");
    bool nightly = perf_json_is(&portfolio, selected_profile, "nightly");
    valid = valid && (nightly || perf_json_is(&portfolio, selected_profile, "targeted"));
    uint32_t profile = perf_json_find(&plan->json, perf_json_find(&plan->json, 0, "profiles"), nightly ? "nightly" : "targeted");
    uint64_t ceiling = 0;
    uint64_t budget = 0;
    uint64_t elapsed = 0;
    valid = valid && programs_unsigned(&plan->json, perf_json_find(&plan->json, profile, "budget_ms"), &ceiling) && programs_unsigned(&portfolio, perf_json_find(&portfolio, 0, "budget_ms"), &budget) && budget > 0 && budget <= ceiling && programs_unsigned(&portfolio, perf_json_find(&portfolio, 0, "elapsed_ms"), &elapsed);
    uint32_t cases = perf_json_find(&portfolio, 0, "cases");
    valid = valid && programs_kind(&portfolio, cases, PERF_JSON_ARRAY) && perf_json_count(&portfolio, cases) == BUSTER_PROGRAM_CASES;
    for (size_t i = 0; valid && i < BUSTER_PROGRAM_CASES; ++i)
    {
        uint32_t item = programs_item(&portfolio, cases, i);
        valid = perf_json_is(&portfolio, perf_json_find(&portfolio, item, "id"), programs_cases[i]) && programs_kind(&portfolio, perf_json_find(&portfolio, item, "reason"), PERF_JSON_STRING);
        valid = valid && (binaries_identified || !perf_json_is(&portfolio, perf_json_find(&portfolio, item, "status"), "complete"));
    }
    bool synthetic = perf_json_is(&portfolio, perf_json_find(&portfolio, 0, "synthetic_degradation"), "true");
    bool fixture = perf_json_is(&dataset.document, perf_json_find(&dataset.document, 0, "kind"), "synthetic_example");
    const size_t expected = nightly ? BUSTER_PROGRAM_CASES : 5;
    PairStatus status = valid ? PAIR_PASS : PAIR_INVALID;
    size_t completed = 0;
    size_t measured = 0;
    bool forced = false;
    fprintf(out, "{\"version\":1,\"portfolio\":\"generated-programs-v1\",\"plan_sha256\":\"%s\",\"identities_complete\":%s,\"profile\":", plan->digest, binaries_identified ? "true" : "false");
    paired_json_value(out, &portfolio, selected_profile);
    fputs(",\"base\":", out);
    paired_json_value(out, &portfolio, perf_json_find(&portfolio, 0, "base"));
    fputs(",\"candidate\":", out);
    paired_json_value(out, &portfolio, perf_json_find(&portfolio, 0, "candidate"));
    fputs(",\"base_compiler_sha256\":", out);
    paired_json_value(out, &portfolio, perf_json_find(&portfolio, 0, "base_compiler_sha256"));
    fputs(",\"candidate_compiler_sha256\":", out);
    paired_json_value(out, &portfolio, perf_json_find(&portfolio, 0, "candidate_compiler_sha256"));
    fprintf(out, ",\"synthetic_degradation\":%s,\"synthetic_fixture\":%s,\"budget_ms\":%llu,\"elapsed_ms\":%llu,\"cases\":[", synthetic ? "true" : "false", fixture ? "true" : "false", (unsigned long long)budget, (unsigned long long)elapsed);
    for (size_t i = 0; i < BUSTER_PROGRAM_CASES; ++i)
    {
        fputs(i ? "," : "", out);
        bool complete = false;
        bool injected = false;
        PairStatus row = programs_case_report(out, plan, profile, &portfolio, i, &dataset, programs_item(&portfolio, cases, i), i < expected, valid, &complete, &injected);
        completed += complete;
        measured += i < expected && row != PAIR_NONE;
        forced = forced || injected;
        if (i < expected && row > status)
        {
            status = row;
        }
        else if (i >= expected && row != PAIR_NONE)
        {
            status = PAIR_INVALID;
        }
    }
    if (valid && completed < expected && status != PAIR_INVALID)
    {
        status = measured == 0 ? PAIR_NONE : PAIR_INVALID;
    }
    if (valid && elapsed > budget)
    {
        status = PAIR_INVALID;
    }
    if (valid && completed == expected && !perf_json_is(&dataset.document, perf_json_find(&dataset.document, 0, "status"), "complete"))
    {
        status = PAIR_INVALID;
    }
    if (valid && synthetic && !forced)
    {
        status = PAIR_INVALID;
    }
    bool qualified = valid && perf_json_is(&dataset.document, perf_json_find(&dataset.document, 0, "kind"), "measured") && !synthetic && status == PAIR_PASS && completed == expected;
    fprintf(out, "],\"completed_cases\":%zu,\"expected_cases\":%zu,\"verdict\":\"%s\",\"qualified\":%s,\"promotable\":false,\"degradation_control\":%s,\"limitations\":[\"Runtime confidence applies to each case, not simultaneously to the portfolio.\",\"Predetermined relative layouts cover a small finite population; copies and repeats add no independent units.\",\"Compile latency is one diagnostic build observation. Frame bytes sum planned frames, not dynamic stack high-water.\",\"Profile budgets are uncalibrated ceilings until approved-host evidence records their actual costs.\",\"Synthetic fixtures may reuse one compiler and test orchestration, not independent code-generation correctness.\",\"No baseline is promoted by this reader; fixed-anchor comparisons remain required by the paired history workflow.\"]}\n", completed, expected, paired_status[status], qualified ? "true" : "false", synthetic ? forced ? "\"forced atomic-access helper detected\"" : "\"forced atomic-access helper missing\"" : "null");
    perf_json_free(&portfolio);
    perf_dataset_free(&dataset);
    return status;
}

static bool programs_self_test(void);

#ifdef BUSTER_PROGRAM_CAPTURE
int programs_reader_main(int argc, char **argv)
#else
int main(int argc, char **argv)
#endif
{
    bool valid = false;
    if (argc == 2 && strcmp(argv[1], "--self-test") == 0)
    {
        valid = programs_self_test();
    }
    else if ((argc == 4 || (argc == 6 && strcmp(argv[4], "--evidence-root") == 0)) && strcmp(argv[1], "report") == 0)
    {
        ProgramPlan plan = {0};
        valid = programs_plan(argv[2], &plan);
        if (valid)
        {
            PairStatus status = programs_report(stdout, &plan, argv[3], argc == 6 ? argv[5] : NULL);
            valid = status != PAIR_INVALID && !ferror(stdout);
        }
        else
        {
            fputs("{\"version\":1,\"verdict\":\"invalid_incomplete\",\"reason\":\"invalid frozen portfolio plan\",\"qualified\":false}\n", stdout);
        }
        perf_json_free(&plan.json);
    }
    else
    {
        fputs("usage: programs --self-test | programs report PLAN PORTFOLIO_MANIFEST [--evidence-root DIR]\n", stderr);
    }
    return valid ? 0 : 1;
}

/* Private public-command fixtures are below their owning reader. */

typedef enum ProgramMutation ProgramMutation;
enum ProgramMutation
{
    PROGRAM_TEST_NONE,
    PROGRAM_TEST_OUTPUT,
    PROGRAM_TEST_CONFIGURATION,
    PROGRAM_TEST_COMPILER,
    PROGRAM_TEST_ORACLE,
    PROGRAM_TEST_SOURCE,
    PROGRAM_TEST_LAYOUT,
    PROGRAM_TEST_ORDER,
    PROGRAM_TEST_COUNTER,
    PROGRAM_TEST_OBJECT_SIZE,
    PROGRAM_TEST_EXCLUDED_OBJECT,
    PROGRAM_TEST_OBSERVATIONS,
    PROGRAM_TEST_EXIT,
    PROGRAM_TEST_WARMUPS,
    PROGRAM_TEST_CORRUPT,
    PROGRAM_TEST_SYMLINK,
    PROGRAM_TEST_OMITTED,
    PROGRAM_TEST_UNSUPPORTED,
    PROGRAM_TEST_UNMEASURED,
    PROGRAM_TEST_UNIDENTIFIED,
    PROGRAM_TEST_MISSING_COMPILER,
    PROGRAM_TEST_BUDGET,
    PROGRAM_TEST_MISSING_INJECTION,
    PROGRAM_TEST_KIND,
    PROGRAM_TEST_PARTIAL
};

typedef struct ProgramFixture ProgramFixture;
struct ProgramFixture
{
    ProgramMutation mutation;
    bool nightly;
    bool degradation;
    bool runtime_regression;
    bool measured;
    bool imported;
    bool code_size_only;
};

static bool programs_write_file(const char *path, PerfBytes bytes)
{
    FILE *file = fopen(path, "wb");
    bool result = file != NULL;
    if (file != NULL)
    {
        result = fwrite(bytes.data, 1, bytes.size, file) == bytes.size;
        result = fclose(file) == 0 && result;
    }
    return result;
}

static bool programs_test_copy(const char *source, const char *destination, bool append)
{
    PerfBuffer bytes = {0};
    bool result = perf_read_file(source, &bytes) && (!append || perf_buffer_byte(&bytes, 1)) && programs_write_file(destination, perf_buffer_bytes(&bytes));
    free(bytes.data);
    return result;
}

static bool programs_test_spawn(char *const *argv, const char *output, bool expected_success)
{
    pid_t child = fork();
    if (child == 0)
    {
        alarm(30);
        int descriptor = open(output, O_WRONLY | O_CREAT | O_TRUNC, 0600);
        int errors = open("/dev/null", O_WRONLY);
        if (descriptor >= 0 && errors >= 0 && dup2(descriptor, STDOUT_FILENO) >= 0 && dup2(errors, STDERR_FILENO) >= 0)
        {
            close(descriptor);
            close(errors);
            execvp(argv[0], argv);
        }
        _exit(127);
    }
    int status = 0;
    pid_t waited = -1;
    do
    {
        waited = child > 0 ? waitpid(child, &status, 0) : -1;
    }
    while (waited < 0 && errno == EINTR);
    bool result = child > 0 && waited == child && WIFEXITED(status) && ((WEXITSTATUS(status) == 0) == expected_success);
    return result;
}

static bool programs_test_binaries(const char *directory)
{
    const char *sources[] = {
        "extern unsigned program_kernel(unsigned); extern int printf(const char *,...); int main(void) { unsigned x=program_kernel(6); printf(\"%u\\n\",x); return x != 7; }\n",
        "__attribute__((noinline)) unsigned program_kernel(unsigned x) { return x+1; } unsigned luaV_execute(unsigned) __attribute__((alias(\"program_kernel\"))); unsigned sqlite3_step(unsigned) __attribute__((alias(\"program_kernel\")));\n",
        "__attribute__((noinline)) unsigned padding(unsigned x) { __asm__ volatile(\".rept 4096; nop; .endr\"); return x+2; }\n",
        "__attribute__((noinline)) unsigned atomic_access_helper(unsigned x) { return x+1; } __attribute__((noinline)) unsigned program_kernel(unsigned x) { return atomic_access_helper(x); } unsigned luaV_execute(unsigned) __attribute__((alias(\"program_kernel\"))); unsigned sqlite3_step(unsigned) __attribute__((alias(\"program_kernel\")));\n"
    };
    bool valid = true;
    char source[4096];
    char objects[4][4096];
    char output[4096];
    const char *compiler = getenv("CC");
    compiler = compiler == NULL || compiler[0] == 0 ? "cc" : compiler;
    snprintf(output, sizeof(output), "%s/build.log", directory);
    for (size_t i = 0; valid && i < 4; ++i)
    {
        snprintf(source, sizeof(source), "%s/%zu.c", directory, i);
        snprintf(objects[i], sizeof(objects[i]), "%s/%zu.o", directory, i);
        valid = programs_write_file(source, perf_literal(sources[i]));
        char *argv[] = {(char *)compiler, "-O0", "-c", source, "-o", objects[i], NULL};
        valid = valid && programs_test_spawn(argv, output, true);
    }
    const size_t orders[4][3] = {
        {0, 1, 2},
        {2, 1, 0},
        {0, 2, 1},
        {1, 2, 0}
    };
    for (size_t side = 0; valid && side < 2; ++side)
    {
        for (size_t layout = 0; valid && layout < BUSTER_PROGRAM_LAYOUTS; ++layout)
        {
            char binary[4096];
            snprintf(binary, sizeof(binary), "%s/%c%zu.bin", directory, side == 0 ? 'a' : 'b', layout);
            char *argv[] = {(char *)compiler, "-no-pie", objects[orders[layout][0] == 1 && side == 1 ? 3 : orders[layout][0]], objects[orders[layout][1] == 1 && side == 1 ? 3 : orders[layout][1]], objects[orders[layout][2] == 1 && side == 1 ? 3 : orders[layout][2]], "-o", binary, NULL};
            valid = programs_test_spawn(argv, output, true);
            char *run[] = {binary, NULL};
            valid = valid && programs_test_spawn(run, output, true);
            PerfBuffer result = {0};
            valid = valid && perf_read_file(output, &result) && perf_bytes_equal(perf_buffer_bytes(&result), perf_literal("7\n"));
            free(result.data);
        }
    }
    return valid;
}

static bool programs_write_resource(FILE *file, const char *directory, const char *id, const char *name, const char *format, bool *first)
{
    char path[4096];
    snprintf(path, sizeof(path), "%s/%s", directory, name);
    PerfBuffer bytes = {0};
    char digest[65];
    bool valid = perf_read_file(path, &bytes) && perf_sha256(perf_buffer_bytes(&bytes), digest);
    if (valid)
    {
        fprintf(file, "%s{\"id\":\"%s\",\"path\":\"%s\",\"format\":\"%s\",\"bytes\":\"%zu\",\"sha256\":\"%s\"}", *first ? "" : ",", id, name, format, bytes.size, digest);
        *first = false;
    }
    free(bytes.data);
    return valid;
}

static bool programs_test_case(const char *root, size_t index, ProgramFixture fixture)
{
    char directory[4096];
    char path[4096];
    char source[4096];
    snprintf(directory, sizeof(directory), "%s/%s", root, programs_cases[index]);
    bool valid = mkdir(directory, 0700) == 0 || errno == EEXIST;
    bool degraded = (fixture.degradation && index == 4 && fixture.mutation != PROGRAM_TEST_MISSING_INJECTION) || (fixture.code_size_only && index == 0);
    ProgramMutation mutation = index == 0 ? fixture.mutation : PROGRAM_TEST_NONE;
    size_t layouts = index == 6 ? 1 : 4;
    size_t rounds = fixture.nightly ? 5 : 3;
    char binary_hash[2][4][65] = {{{0}}};
    uint64_t object_bytes[2] = {0};
    uint64_t generated_bytes[2] = {0};
    for (size_t side = 0; valid && side < 2; ++side)
    {
        for (size_t object = 0; valid && object < 3; ++object)
        {
            size_t original = side == 1 && degraded && object == 1 ? 3 : object;
            snprintf(source, sizeof(source), "%s/%zu.o", root, original);
            snprintf(path, sizeof(path), "%s/%c%zu.o", directory, side == 0 ? 'a' : 'b', object);
            valid = programs_test_copy(source, path, mutation == PROGRAM_TEST_EXCLUDED_OBJECT && side == 1 && object == 0);
            PerfBuffer bytes = {0};
            uint64_t size = 0;
            valid = valid && perf_read_file(path, &bytes) && programs_object_size(perf_buffer_bytes(&bytes), &size);
            object_bytes[side] += size;
            generated_bytes[side] += ((object != 0 || index == 5) && (object != 2 || index == 6)) ? size : 0;
            free(bytes.data);
        }
        for (size_t layout = 0; valid && layout < layouts; ++layout)
        {
            bool duplicate = side == 0 && layout == 1 && mutation == PROGRAM_TEST_LAYOUT;
            snprintf(source, sizeof(source), "%s/%c%zu.bin", root, side == 1 && degraded ? 'b' : 'a', duplicate ? 0 : layout);
            snprintf(path, sizeof(path), "%s/%c%zu.bin", directory, side == 0 ? 'a' : 'b', layout);
            valid = programs_test_copy(source, path, duplicate);
            PerfBuffer bytes = {0};
            valid = valid && perf_read_file(path, &bytes) && perf_sha256(perf_buffer_bytes(&bytes), binary_hash[side][layout]);
            free(bytes.data);
        }
    }
    snprintf(path, sizeof(path), "%s/expected.txt", directory);
    valid = valid && programs_write_file(path, perf_literal("7\n"));
    snprintf(path, sizeof(path), "%s/actual.txt", directory);
    valid = valid && programs_write_file(path, perf_literal(mutation == PROGRAM_TEST_OUTPUT ? "8\n" : "7\n"));
    snprintf(path, sizeof(path), "%s/observations.txt", directory);
    FILE *observations = valid ? fopen(path, "w") : NULL;
    valid = observations != NULL;
    if (observations != NULL)
    {
        if (mutation != PROGRAM_TEST_WARMUPS)
        {
            fprintf(observations, "time-runs: completed warmups: rounds=1 slots=%zu\n", layouts * 3);
        }
        static const size_t order[] = {0, 1, 11, 2, 10, 3, 9, 4, 8, 5, 7, 6};
        for (size_t round = 0; round < rounds; ++round)
        {
            for (size_t slot = 0; slot < layouts * 3; ++slot)
            {
                size_t position = layouts == 4 ? (order[slot] + round) % 12 : round < 3 ? (slot + round) % 3 : (2 - slot + round) % 3;
                size_t side = position % 3;
                size_t layout = position / 3;
                bool omitted = mutation == PROGRAM_TEST_OBSERVATIONS && round + 1 == rounds && slot + 1 == layouts * 3;
                if (!omitted)
                {
                    unsigned wall = side == 1 && index == 0 && fixture.runtime_regression ? 102 : 100;
                    fprintf(observations, "run %zu list 1 %s", round + 1, paired_roles[side]);
                    if (layouts > 1)
                    {
                        fprintf(observations, " placement %zu", layout + 1);
                    }
                    fprintf(observations, " copy 1: %u.000 ms wall, 10.000 ms user, 0.000 ms system, 1 KiB wait4 peak, 0 minor faults, 0 major, 0 user cycles, 0 instructions, status %u\n", wall, mutation == PROGRAM_TEST_EXIT && round == 0 && slot == 0);
                }
            }
        }
        fputs("time-runs: done, 0 failed processes\n", observations);
        valid = fclose(observations) == 0 && valid;
    }
    snprintf(path, sizeof(path), "%s/plan.json", directory);
    FILE *file = valid ? fopen(path, "w") : NULL;
    valid = file != NULL;
    if (file != NULL)
    {
        fprintf(file, "{\"version\":1,\"case\":\"%s\",\"unit\":\"relative-layout\",\"layouts\":[", programs_cases[index]);
        for (size_t i = 0; i < layouts; ++i)
        {
            fprintf(file, "%s\"%s\"", i ? "," : "", index == 6 ? "fixed" : programs_layouts[i]);
        }
        fprintf(file, "],\"sessions\":1,\"rounds\":%zu,\"rounds_per_block\":1,\"copies\":1,\"warmups\":1,\"metrics\":[{\"name\":\"wall_ms\",\"role\":\"primary\",\"budget_ppm\":10000}]}\n", rounds);
        valid = fclose(file) == 0 && valid;
    }
    PerfBuffer plan_bytes = {0};
    char plan_digest[65];
    valid = valid && perf_read_file(path, &plan_bytes) && perf_sha256(perf_buffer_bytes(&plan_bytes), plan_digest);
    free(plan_bytes.data);
    snprintf(path, sizeof(path), "%s/manifest.bmf.json", directory);
    file = valid ? fopen(path, "w") : NULL;
    valid = file != NULL;
    if (file != NULL)
    {
        fprintf(file, "{\"format\":\"buster-benchmark\",\"version\":1,\"id\":\"%s-fixture\",\"kind\":\"%s\",\"status\":\"complete\",\"recorded_at\":\"2026-11-30T00:00:00Z\",\"producer\":{\"name\":\"programs-self-test\",\"version\":\"1\"},\"limitations\":[\"Synthetic times and metadata; actual original ELF fixtures.\"],\"resources\":[", programs_cases[index], fixture.imported ? "imported" : mutation == PROGRAM_TEST_KIND || fixture.measured ? "measured" : "synthetic_example");
        bool first = true;
        valid = programs_write_resource(file, directory, "observations", "observations.txt", "time-runs-v2", &first) && programs_write_resource(file, directory, "oracle-output", "expected.txt", "text", &first) && programs_write_resource(file, directory, "head-output", "actual.txt", "text", &first);
        for (size_t side = 0; valid && side < 2; ++side)
        {
            for (size_t object = 0; valid && object < 3; ++object)
            {
                char id[80];
                char name[80];
                snprintf(id, sizeof(id), "%s-object-%zu", paired_roles[side], object);
                snprintf(name, sizeof(name), "%c%zu.o", side == 0 ? 'a' : 'b', object);
                valid = programs_write_resource(file, directory, id, name, "elf", &first);
            }
            for (size_t layout = 0; valid && layout < layouts; ++layout)
            {
                char id[80];
                char name[80];
                snprintf(id, sizeof(id), "%s-binary-%zu", paired_roles[side], layout);
                snprintf(name, sizeof(name), "%c%zu.bin", side == 0 ? 'a' : 'b', layout);
                valid = programs_write_resource(file, directory, id, name, "elf", &first);
            }
        }
        fprintf(file, "],\"extensions\":{\"paired\":{\"plan_sha256\":\"%s\",\"toolchain\":\"%064x\",\"corpus\":\"%064x\",\"host\":\"%064x\",\"recipe\":\"%064x\",\"harness\":\"%064x\"", plan_digest, 3, 6, 1, 7, 5);
        for (size_t side = 0; side < 3; ++side)
        {
            fprintf(file, ",\"%s\":{\"source\":\"%040x\",\"binaries\":[", paired_roles[side], side == 1 ? 2 : 1);
            for (size_t layout = 0; layout < layouts; ++layout)
            {
                fprintf(file, "%s\"%s\"", layout ? "," : "", binary_hash[side == 1 ? 1 : 0][layout]);
            }
            fputs("]}", file);
        }
        fprintf(file, "},\"program_quality\":{\"version\":1,\"portfolio\":\"generated-programs-v1\",\"case\":\"%s\",\"workload\":\"%064x\",\"configuration\":\"%064x\",\"synthetic_degradation\":%s,\"candidate_override\":%s,\"layout_symbols\":[\"main\",\"%s\"],\"oracle\":{\"compiler\":\"clang\",\"compiler_sha256\":\"%064x\",\"binary\":\"main-binary-0\",\"output\":\"oracle-output\",\"exit_status\":0,\"objects\":[{\"name\":\"driver.o\",\"resource\":\"main-object-0\"},{\"name\":\"kernel.o\",\"resource\":\"main-object-1\"},{\"name\":\"padding.o\",\"resource\":\"main-object-2\"}]},\"roles\":{", programs_cases[index], 6, 7, fixture.degradation ? "true" : "false", fixture.degradation && index == 4 ? "\"--helper-forms=atomic-access\"" : "null", index == 5 ? "luaV_execute" : index == 6 ? "sqlite3_step" : "program_kernel", mutation == PROGRAM_TEST_ORACLE ? 11 : 9);
        static const char *const names[] = {"driver.o", "kernel.o", "padding.o"};
        static const size_t orders[4][3] = {{0, 1, 2}, {2, 1, 0}, {0, 2, 1}, {1, 2, 0}};
        for (size_t side = 0; side < 3; ++side)
        {
            fprintf(file, "%s\"%s\":{\"source\":\"%040x\",\"compiler_sha256\":\"%064x\",\"workload\":\"%064x\",\"configuration\":\"%064x\",\"compile_wall_ns\":\"100000000\",\"quality\":{", side ? "," : "", paired_roles[side], side == 1 ? mutation == PROGRAM_TEST_SOURCE ? 3 : 2 : 1, side == 1 ? mutation == PROGRAM_TEST_COMPILER ? 13 : 12 : 11, 6, mutation == PROGRAM_TEST_CONFIGURATION && side == 1 ? 8 : 7);
            for (size_t metric = 0; metric < BUSTER_PROGRAM_METRICS; ++metric)
            {
                fprintf(file, "%s\"%s\":", metric ? "," : "", programs_metrics[metric]);
                if (mutation == PROGRAM_TEST_COUNTER && metric == 6)
                {
                    fputs("null", file);
                }
                else
                {
                    uint64_t value = metric == 0 ? object_bytes[side == 1 ? 1 : 0] + (mutation == PROGRAM_TEST_OBJECT_SIZE ? 1u : 0u) : metric == 7 ? generated_bytes[side == 1 ? 1 : 0] : metric == 6 && side == 1 && degraded && !fixture.code_size_only ? 1 : 0;
                    fprintf(file, "\"%llu\"", (unsigned long long)value);
                }
            }
            fputs("},\"objects\":[", file);
            for (size_t object = 0; object < 3; ++object)
            {
                fprintf(file, "%s{\"name\":\"%s\",\"resource\":\"%s-object-%zu\"}", object ? "," : "", names[object], side == 1 ? "head" : "main", object);
            }
            fputs("],\"layouts\":[", file);
            for (size_t layout = 0; layout < layouts; ++layout)
            {
                fprintf(file, "%s{\"id\":\"%s\",\"order\":[", layout ? "," : "", index == 6 ? "fixed" : programs_layouts[layout]);
                for (size_t object = 0; object < 3; ++object)
                {
                    size_t number = mutation == PROGRAM_TEST_ORDER && object == 1 ? orders[layout][0] : orders[layout][object];
                    fprintf(file, "%s\"%s\"", object ? "," : "", names[number]);
                }
                fprintf(file, "],\"binary\":\"%s-binary-%zu\",\"output\":\"%s\",\"oracle_output\":\"oracle-output\",\"exit_status\":0,\"oracle_exit_status\":0}", side == 1 ? "head" : "main", layout, side == 1 ? "head-output" : "oracle-output");
            }
            fputs("]}", file);
        }
        fputs("}}}}\n", file);
        valid = fclose(file) == 0 && valid;
    }
    if (valid && (mutation == PROGRAM_TEST_CORRUPT || mutation == PROGRAM_TEST_SYMLINK))
    {
        snprintf(path, sizeof(path), "%s/actual.txt", directory);
        if (mutation == PROGRAM_TEST_CORRUPT)
        {
            valid = programs_write_file(path, perf_literal("changed\n"));
        }
        else
        {
            valid = unlink(path) == 0 && symlink("expected.txt", path) == 0;
        }
    }
    return valid;
}

static bool programs_test_fixture(const char *directory, const ProgramPlan *plan, ProgramFixture fixture)
{
    bool valid = true;
    size_t count = fixture.nightly ? BUSTER_PROGRAM_CASES : 5;
    for (size_t i = 0; valid && i < count; ++i)
    {
        valid = programs_test_case(directory, i, fixture);
    }
    char path[4096];
    snprintf(path, sizeof(path), "%s/portfolio.json", directory);
    FILE *file = valid ? fopen(path, "w") : NULL;
    valid = file != NULL;
    if (file != NULL)
    {
        unsigned budget = fixture.nightly ? 600000 : 120000;
        fprintf(file, "{\"version\":1,\"portfolio\":\"generated-programs-v1\",\"profile\":\"%s\",\"plan_sha256\":\"%s\",\"base\":\"%040x\",\"candidate\":\"%040x\",\"base_compiler_sha256\":\"%064x\",\"candidate_compiler_sha256\":", fixture.nightly ? "nightly" : "targeted", plan->digest, 1, 2, 11);
        if (fixture.mutation == PROGRAM_TEST_UNIDENTIFIED || fixture.mutation == PROGRAM_TEST_MISSING_COMPILER)
        {
            fputs("null", file);
        }
        else
        {
            fprintf(file, "\"%064x\"", 12);
        }
        fprintf(file, ",\"synthetic_degradation\":%s,\"budget_ms\":%u,\"elapsed_ms\":%u,\"cases\":[", fixture.degradation ? "true" : "false", budget, fixture.mutation == PROGRAM_TEST_BUDGET ? budget + 1 : 1);
        size_t rows = fixture.mutation == PROGRAM_TEST_OMITTED ? BUSTER_PROGRAM_CASES - 1 : BUSTER_PROGRAM_CASES;
        for (size_t i = 0; i < rows; ++i)
        {
            const char *status = i >= count ? "not_selected" : fixture.mutation == PROGRAM_TEST_UNMEASURED || fixture.mutation == PROGRAM_TEST_UNIDENTIFIED ? "not_measured" : fixture.mutation == PROGRAM_TEST_UNSUPPORTED && i == 0 ? "unsupported" : "complete";
            fprintf(file, "%s{\"id\":\"%s\",\"status\":\"%s\",\"reason\":\"synthetic reader fixture\",\"plan\":\"%s-plan\",\"manifest\":\"%s-manifest\"}", i ? "," : "", programs_cases[i], status, programs_cases[i], programs_cases[i]);
        }
        fputs("]}\n", file);
        valid = fclose(file) == 0 && valid;
    }
    snprintf(path, sizeof(path), "%s/manifest.bmf.json", directory);
    file = valid ? fopen(path, "w") : NULL;
    valid = file != NULL;
    if (file != NULL)
    {
        fprintf(file, "{\"format\":\"buster-benchmark\",\"version\":1,\"id\":\"programs-fixture\",\"kind\":\"%s\",\"status\":\"%s\",\"recorded_at\":\"2026-11-30T00:00:00Z\",\"producer\":{\"name\":\"programs-self-test\",\"version\":\"1\"},\"limitations\":[\"Synthetic timings and metadata; original generated ELF fixtures.\"],\"resources\":[", fixture.imported ? "imported" : fixture.measured ? "measured" : "synthetic_example", fixture.mutation == PROGRAM_TEST_PARTIAL ? "partial" : "complete");
        bool first = true;
        valid = programs_write_resource(file, directory, "portfolio", "portfolio.json", "program-portfolio-v1", &first);
        for (size_t i = 0; valid && i < count; ++i)
        {
            char id[80];
            char name[80];
            snprintf(id, sizeof(id), "%s-plan", programs_cases[i]);
            snprintf(name, sizeof(name), "%s/plan.json", programs_cases[i]);
            valid = programs_write_resource(file, directory, id, name, "json", &first);
            snprintf(id, sizeof(id), "%s-manifest", programs_cases[i]);
            snprintf(name, sizeof(name), "%s/manifest.bmf.json", programs_cases[i]);
            valid = valid && programs_write_resource(file, directory, id, name, "json", &first);
        }
        fputs("]}\n", file);
        valid = fclose(file) == 0 && valid;
    }
    return valid;
}

static void programs_test_report(const char *directory, const char *plan_path, const ProgramPlan *plan, ProgramFixture fixture, PairStatus expected, size_t completed)
{
    bool valid = programs_test_fixture(directory, plan, fixture);
    perf_expect(valid, "write integrity-bound generated-program fixture");
    char manifest[4096];
    char output[4096];
    snprintf(manifest, sizeof(manifest), "%s/manifest.bmf.json", directory);
    snprintf(output, sizeof(output), "%s/report.json", directory);
    char *argv[] = {"/proc/self/exe", "report", (char *)plan_path, manifest, NULL};
    valid = valid && programs_test_spawn(argv, output, expected != PAIR_INVALID);
    perf_expect(valid, "public report command exit status");
    PerfJson report = {0};
    valid = valid && paired_load_json(output, &report, NULL);
    perf_expect(valid && perf_json_is(&report, perf_json_find(&report, 0, "verdict"), paired_status[expected]), "portfolio verdict retains failures, uncertainty and known effects");
    uint64_t actual = UINT64_MAX;
    perf_expect(valid && programs_unsigned(&report, perf_json_find(&report, 0, "completed_cases"), &actual) && actual == completed, "exact completed portfolio coverage");
    perf_expect(valid && perf_json_is(&report, perf_json_find(&report, 0, "qualified"), "false") && perf_json_is(&report, perf_json_find(&report, 0, "promotable"), "false"), "synthetic, imported and invalid fixtures never qualify or promote compiler revisions");
    if (valid && completed == (fixture.nightly ? 7u : 5u))
    {
        uint32_t cases = perf_json_find(&report, 0, "cases");
        uint32_t row = programs_item(&report, cases, fixture.nightly ? 6 : 0);
        perf_expect(perf_json_is(&report, perf_json_find(&report, row, "independent_units"), fixture.nightly ? "1" : "4"), "repeated runs do not become independent layouts");
    }
    if (valid && fixture.degradation && expected == PAIR_REGRESSION)
    {
        perf_expect(perf_json_is(&report, perf_json_find(&report, 0, "degradation_control"), "forced atomic-access helper detected"), "named forced-helper control reaches the report verdict");
    }
    if (valid && fixture.code_size_only)
    {
        uint32_t cases = perf_json_find(&report, 0, "cases");
        uint32_t row = programs_item(&report, cases, 0);
        uint32_t metrics = perf_json_find(&report, perf_json_find(&report, row, "quality"), "metrics");
        uint32_t total = perf_json_find(&report, programs_item(&report, metrics, 0), "values");
        uint32_t generated = perf_json_find(&report, programs_item(&report, metrics, 7), "values");
        uint64_t sizes[4] = {0};
        bool parsed = programs_unsigned(&report, programs_item(&report, total, 0), &sizes[0]) && programs_unsigned(&report, programs_item(&report, total, 1), &sizes[1]) && programs_unsigned(&report, programs_item(&report, generated, 0), &sizes[2]) && programs_unsigned(&report, programs_item(&report, generated, 1), &sizes[3]);
        perf_expect(parsed && (unsigned __int128)sizes[1] * 1000000 <= (unsigned __int128)sizes[0] * 1010000 && (unsigned __int128)sizes[3] * 1000000 > (unsigned __int128)sizes[2] * 1010000, "fixed layout padding cannot dilute a genuine generated-code-size regression");
    }
    perf_json_free(&report);
}

static void programs_test_cleanup(const char *directory)
{
    for (size_t level = 0; level <= BUSTER_PROGRAM_CASES; ++level)
    {
        char path[4096];
        snprintf(path, sizeof(path), "%s%s%s", directory, level < BUSTER_PROGRAM_CASES ? "/" : "", level < BUSTER_PROGRAM_CASES ? programs_cases[level] : "");
        DIR *opened = opendir(path);
        struct dirent *entry;
        while (opened != NULL && (entry = readdir(opened)) != NULL)
        {
            if (strcmp(entry->d_name, ".") != 0 && strcmp(entry->d_name, "..") != 0)
            {
                char file[8192];
                snprintf(file, sizeof(file), "%s/%s", path, entry->d_name);
                unlink(file);
            }
        }
        if (opened != NULL)
        {
            closedir(opened);
        }
        rmdir(path);
    }
}

static bool programs_self_test(void)
{
    char directory[] = "/tmp/buster-programs-XXXXXX";
    bool valid = mkdtemp(directory) != NULL && programs_test_binaries(directory);
    perf_expect(valid, "build and execute original relative-layout ELF fixtures");
    const char *plan_path = "tools/performance/plans/program-quality-v1.json";
    ProgramPlan plan = {0};
    valid = valid && programs_plan(plan_path, &plan);
    perf_expect(valid, "frozen program-quality portfolio plan");
    if (valid)
    {
        programs_test_report(directory, plan_path, &plan, (ProgramFixture){0}, PAIR_PASS, 5);
        programs_test_report(directory, plan_path, &plan, (ProgramFixture){.imported = true}, PAIR_PASS, 5);
        programs_test_report(directory, plan_path, &plan, (ProgramFixture){.runtime_regression = true}, PAIR_REGRESSION, 5);
        programs_test_report(directory, plan_path, &plan, (ProgramFixture){.code_size_only = true}, PAIR_REGRESSION, 5);
        programs_test_report(directory, plan_path, &plan, (ProgramFixture){.degradation = true}, PAIR_REGRESSION, 5);
        programs_test_report(directory, plan_path, &plan, (ProgramFixture){.nightly = true}, PAIR_UNCERTAIN, 7);
        programs_test_report(directory, plan_path, &plan, (ProgramFixture){.mutation = PROGRAM_TEST_COUNTER}, PAIR_UNCERTAIN, 5);
        programs_test_report(directory, plan_path, &plan, (ProgramFixture){.mutation = PROGRAM_TEST_ORACLE, .measured = true}, PAIR_INVALID, 4);
        const ProgramMutation bad[] = {
            PROGRAM_TEST_OUTPUT,
            PROGRAM_TEST_CONFIGURATION,
            PROGRAM_TEST_COMPILER,
            PROGRAM_TEST_SOURCE,
            PROGRAM_TEST_LAYOUT,
            PROGRAM_TEST_ORDER,
            PROGRAM_TEST_OBJECT_SIZE,
            PROGRAM_TEST_EXCLUDED_OBJECT,
            PROGRAM_TEST_OBSERVATIONS,
            PROGRAM_TEST_EXIT,
            PROGRAM_TEST_WARMUPS,
            PROGRAM_TEST_CORRUPT,
            PROGRAM_TEST_KIND
        };
        for (size_t i = 0; i < sizeof(bad) / sizeof(*bad); ++i)
        {
            programs_test_report(directory, plan_path, &plan, (ProgramFixture){.mutation = bad[i]}, PAIR_INVALID, 4);
        }
        programs_test_report(directory, plan_path, &plan, (ProgramFixture){.mutation = PROGRAM_TEST_UNSUPPORTED}, PAIR_INVALID, 4);
        programs_test_report(directory, plan_path, &plan, (ProgramFixture){.mutation = PROGRAM_TEST_UNMEASURED}, PAIR_NONE, 0);
        programs_test_report(directory, plan_path, &plan, (ProgramFixture){.mutation = PROGRAM_TEST_UNIDENTIFIED}, PAIR_NONE, 0);
        programs_test_report(directory, plan_path, &plan, (ProgramFixture){.mutation = PROGRAM_TEST_MISSING_COMPILER}, PAIR_INVALID, 0);
        programs_test_report(directory, plan_path, &plan, (ProgramFixture){.mutation = PROGRAM_TEST_BUDGET}, PAIR_INVALID, 5);
        programs_test_report(directory, plan_path, &plan, (ProgramFixture){.mutation = PROGRAM_TEST_PARTIAL}, PAIR_INVALID, 5);
        programs_test_report(directory, plan_path, &plan, (ProgramFixture){.mutation = PROGRAM_TEST_OMITTED}, PAIR_INVALID, 0);
        programs_test_report(directory, plan_path, &plan, (ProgramFixture){.degradation = true, .mutation = PROGRAM_TEST_MISSING_INJECTION}, PAIR_INVALID, 5);
        // Last: fixture writes intentionally turn this member into a symlink.
        programs_test_report(directory, plan_path, &plan, (ProgramFixture){.mutation = PROGRAM_TEST_SYMLINK}, PAIR_INVALID, 4);
    }
    perf_json_free(&plan.json);
    programs_test_cleanup(directory);
    printf("programs: %u checks, %u failures\n", perf_checks, perf_failures);
    return valid && perf_failures == 0;
}
