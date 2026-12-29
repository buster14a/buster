// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// `wf_equiv same` (#6507), which tests/compiler/equiv.c includes: whether the drivers of another build, of the engine's other host
// version for one, write the objects that this build's drivers do, byte for byte. Then what wf_equiv proves of one build's code holds for
// the other's, so nothing is proved here.
//
// The units, their flags and their texts are those of a comparison with clang, by the same functions (eq_preprocess, eq_clang_takes and
// eq_compile_with_ours). So the objects are those that it judges. --known is the same list, too: it names the units that our compilers may
// refuse, and then both builds have to, with one message.

typedef struct EqSame EqSame;
struct EqSame
{
    bool same[2];    // whether both builds' buster-cc, and both builds' buster-opt, give one object
    bool refused[2]; // or refuse the unit with one message, or clang can't even preprocess it
    char why[200];   // the first thing that is wrong, or nothing
};

typedef struct EqSameWork EqSameWork;
struct EqSameWork
{
    const EqOptions* opt;
    const EqUnit* units;
    EqSame* states;
};

// Where the files at two paths first differ, or -1 if they have the same bytes. A file that can't be read differs from every other.
static int64_t eq_first_difference(const char* a, const char* b)
{
    uint64_t bytes[2] = { 0u, 0u };
    uint8_t* const file[2] = { (uint8_t*)wf_corpus_read_file(a, &bytes[0]), (uint8_t*)wf_corpus_read_file(b, &bytes[1]) };
    const uint64_t both = bytes[0] < bytes[1] ? bytes[0] : bytes[1];
    uint64_t at = 0u;
    while (file[0] != NULL && file[1] != NULL && at < both && file[0][at] == file[1][at])
    {
        at += 1u;
    }
    const bool same = file[0] != NULL && file[1] != NULL && bytes[0] == bytes[1] && at == both;
    free(file[0]);
    free(file[1]);
    return same ? -1 : (int64_t)at;
}

// Compiles a unit's TEXT with both builds' driver C, and compares what they leave: two objects, or two refusals.
static void eq_same_from(const EqSameWork* w, uint32_t unit, const char* text, uint32_t c)
{
    static const char* const sides[2] = { "first", "second" };
    EqSame* const s = &w->states[unit];
    char object[PATH_MAX];
    char kept[2][PATH_MAX];
    char messages[2][PATH_MAX];
    bool made[2];
    // One name for both, since a message or an object may have it.
    eq_unit_path(w->opt, unit, "o", object);
    for (uint32_t side = 0u; side < 2u; side += 1u)
    {
        eq_unit_path(w->opt, unit, side == 0u ? "first.o" : "second.o", kept[side]);
        eq_unit_path(w->opt, unit, side == 0u ? "first.messages" : "second.messages", messages[side]);
        (void)unlink(object);
        made[side] = eq_compile_with_ours(w->opt, side == 0u ? w->opt->ours[c] : w->opt->others[c], c, &w->units[unit], text, object, messages[side]);
        made[side] = made[side] && rename(object, kept[side]) == 0;
    }
    if (made[0] != made[1])
    {
        const uint32_t refuses = made[0] ? 1u : 0u; // which build
        char first[120];
        eq_first_error(messages[refuses], first, sizeof(first));
        snprintf(s->why, sizeof(s->why), "only the %s build's %s refuses it: %s", sides[refuses], eq_compilers[c], first);
    }
    else
    {
        const int64_t at = made[0] ? eq_first_difference(kept[0], kept[1]) : eq_first_difference(messages[0], messages[1]);
        s->same[c] = made[0] && at < 0;
        s->refused[c] = !made[0] && at < 0;
        if (at >= 0)
        {
            snprintf(s->why, sizeof(s->why), "the two builds' %s give different %s, from byte %lld on", eq_compilers[c], made[0] ? "objects" : "messages", (long long)at);
        }
    }
}

static void eq_work_same(void* of, uint32_t unit)
{
    static const char* const suffixes[7] = { "i", "o", "first.o", "second.o", "messages", "first.messages", "second.messages" };
    const EqSameWork* const w = (const EqSameWork*)of;
    const EqUnit* const u = &w->units[unit];
    EqSame* const s = &w->states[unit];
    char path[7][PATH_MAX];
    for (uint32_t i = 0u; i < 7u; i += 1u)
    {
        eq_unit_path(w->opt, unit, suffixes[i], path[i]);
    }
    const bool ours = eq_preprocess(w->opt, u, true, path[0], path[4]) && eq_clang_takes(w->opt, u, path[0], path[4]);
    if (ours || eq_preprocess(w->opt, u, false, path[0], path[4]))
    {
        for (uint32_t c = 0u; c < 2u && s->why[0] == '\0'; c += 1u)
        {
            eq_same_from(w, unit, path[0], c);
        }
    }
    else
    {
        s->refused[0] = true;
        s->refused[1] = true;
    }
    for (uint32_t i = 0u; i < 7u; i += 1u)
    {
        (void)unlink(path[i]);
    }
}

// Whether every unit has the same objects from both builds. Says what was compared, and names each unit where something differs.
static bool eq_run_same(const EqOptions* opt, const EqUnit* units, uint32_t unit_count)
{
    EqShared* const shared = (EqShared*)eq_share(sizeof(EqShared));
    EqSame* const states = (EqSame*)eq_share(unit_count * sizeof(EqSame));
    EqSameWork w = { .opt = opt, .units = units, .states = states };
    EqKnown* known = NULL;
    const uint32_t known_count = opt->known != NULL ? eq_read_known(opt->known, &known) : 0u;
    const bool ran = eq_in_processes(opt->jobs, unit_count, shared, eq_work_same, &w);
    uint32_t same[2] = { 0u, 0u };
    uint32_t refused[2] = { 0u, 0u };
    uint32_t wrong = 0u;
    for (uint32_t u = 0u; u < unit_count; u += 1u)
    {
        EqSame* const s = &states[u];
        for (uint32_t c = 0u; c < 2u; c += 1u)
        {
            const bool expected = s->refused[c] && eq_expects(known, known_count, units[u].name, c, "-", "refused");
            if (s->refused[c] && !expected && s->why[0] == '\0')
            {
                snprintf(s->why, sizeof(s->why), "both builds' %s or clang refuse it, which isn't known", eq_compilers[c]);
            }
            same[c] += s->same[c] ? 1u : 0u;
            refused[c] += expected ? 1u : 0u;
        }
        if (s->why[0] != '\0')
        {
            printf("%s: %s\n", units[u].name, s->why);
        }
        wrong += s->why[0] != '\0' ? 1u : 0u;
    }
    if (!ran)
    {
        printf("wf_equiv: a process failed\n");
    }
    printf("two builds: %u units, %u of them not the same. The same bytes: %u objects of buster-cc and %u of buster-opt -O2. Refused, as is known: %u and %u\n", unit_count, wrong, same[0], same[1],
           refused[0], refused[1]);
    free(known);
    return ran && wrong == 0u;
}
