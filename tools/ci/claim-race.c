// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The judge of the vector draw's race (.github/workflows/vector-claim-race.yml; docs/ci.md, "Permissions and the race
// fixture"):
//
//   claim-race judge RACE ATTEMPT < ARTIFACT-NAMES
//   claim-race --self-test
//
// RACE holds the racers' outcomes, race-ATTEMPT-racer-*/outcomes: `field TAB value` lines, `racer`, `verdict`, `late`,
// `control` and `took`, the item. Standard input has the run's artifacts' names. The collector's assignment is the one
// named vector-O0-ATTEMPT-assign-1 with `-ITEMxRACER` for each item. Each assigned item must have been taken by exactly
// the racer its assignment names, by none that didn't qualify, with min(4, qualifying racers) items assigned and all 16
// racers reporting. The control round's count of uploads of one name is reported alone. Writes RACE/summary.md and adds
// it to $GITHUB_STEP_SUMMARY. CI tooling, with no vector path.

#define _GNU_SOURCE
#include <glob.h>
#include <limits.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define BUSTER_RACE_RACERS 16
#define BUSTER_RACE_ITEMS 4
#define BUSTER_RACE_TEXT 64
#define BUSTER_RACE_HELD 64

typedef struct Racer Racer;
struct Racer
{
    char racer[BUSTER_RACE_TEXT];
    char verdict[BUSTER_RACE_TEXT];
    char late[BUSTER_RACE_TEXT];
    char control[BUSTER_RACE_TEXT];
    char took[BUSTER_RACE_TEXT];
};

typedef struct Held Held;
struct Held
{
    char item[BUSTER_RACE_TEXT];
    // The racer the collector assigned the item to, and the last one that took it; empty for none.
    char holder[BUSTER_RACE_TEXT];
    char taker[BUSTER_RACE_TEXT];
};

typedef struct Race Race;
struct Race
{
    Held held[BUSTER_RACE_HELD];
    uint32_t held_count;
    uint32_t assigned;
    // The failures, a line each after `- FAILED: `.
    char failures[16384];
    size_t failures_length;
    uint32_t failure_count;
};

__attribute__((format(printf, 2, 3))) static void race_fail(Race* race, const char* format, ...)
{
    char text[512];
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(text, sizeof(text), format, arguments);
    va_end(arguments);
    const size_t room = sizeof(race->failures) - race->failures_length;
    const int length = snprintf(race->failures + race->failures_length, room, "- FAILED: %s\n", text);
    race->failures_length += length > 0 && (size_t)length < room ? (size_t)length : 0;
    race->failure_count += 1;
}

static void copy_text(char out[BUSTER_RACE_TEXT], const char* text, size_t length)
{
    snprintf(out, BUSTER_RACE_TEXT, "%.*s", (int)(length < BUSTER_RACE_TEXT ? length : BUSTER_RACE_TEXT - 1), text);
}

// The item's entry, made where there is none.
static Held* race_item(Race* race, const char* item)
{
    Held* found = NULL;
    for (uint32_t i = 0; found == NULL && i < race->held_count; i += 1)
    {
        found = strcmp(race->held[i].item, item) == 0 ? &race->held[i] : NULL;
    }
    if (found == NULL)
    {
        if (race->held_count == BUSTER_RACE_HELD)
        {
            fputs("claim-race: too many items\n", stderr);
            exit(1);
        }
        found = &race->held[race->held_count];
        race->held_count += 1;
        *found = (Held){ 0 };
        copy_text(found->item, item, strlen(item));
    }
    return found;
}

// Whether `text` is nothing but `-ITEMxRACER` pairs, ITEM a lower-case letter and digits and RACER digits.
static bool assignment_pairs(const char* text)
{
    static const char digits[] = "0123456789";
    const char* at = text;
    bool valid = true;
    while (valid && *at != 0)
    {
        const size_t item = at[0] == '-' && at[1] >= 'a' && at[1] <= 'z' ? strspn(at + 2, digits) : 0;
        const size_t racer = item != 0 && at[2 + item] == 'x' ? strspn(at + 3 + item, digits) : 0;
        valid = racer != 0;
        at += valid ? 3 + item + racer : 0;
    }
    return valid;
}

// Reads the assignment among `names`, a line each, into the race's holders, and counts the control's uploads.
static void race_names(Race* race, const char* names, const char* attempt, char* assignment, size_t capacity, uint32_t* controls)
{
    char prefix[BUSTER_RACE_TEXT * 2];
    char control[BUSTER_RACE_TEXT * 2];
    snprintf(prefix, sizeof(prefix), "vector-O0-%s-assign-1", attempt);
    snprintf(control, sizeof(control), "race-%s-control", attempt);
    uint32_t found = 0;
    assignment[0] = 0;
    for (const char* at = names; *at != 0; )
    {
        const size_t length = strcspn(at, "\n");
        char name[1024];
        snprintf(name, sizeof(name), "%.*s", (int)(length < sizeof(name) ? length : sizeof(name) - 1), at);
        if (strncmp(name, prefix, strlen(prefix)) == 0 && assignment_pairs(name + strlen(prefix)))
        {
            found += 1;
            snprintf(assignment, capacity, "%s", name);
        }
        *controls += strcmp(name, control) == 0;
        at += length + (at[length] != 0);
    }
    if (found != 1)
    {
        race_fail(race, "%u assignments", found);
    }
    for (char* at = found == 1 ? strchr(assignment + strlen(prefix), '-') : NULL; at != NULL; at = strchr(at + 1, '-'))
    {
        char item[BUSTER_RACE_TEXT];
        const size_t length = strcspn(at + 1, "x");
        copy_text(item, at + 1, length);
        Held* held = race_item(race, item);
        race->assigned += held->holder[0] == 0;
        copy_text(held->holder, at + 2 + length, strcspn(at + 2 + length, "-"));
    }
}

static bool read_racer(const char* path, Racer* racer)
{
    *racer = (Racer){ 0 };
    const struct
    {
        const char* name;
        char* value;
    } fields[] = {
        { "racer\t", racer->racer },
        { "verdict\t", racer->verdict },
        { "late\t", racer->late },
        { "control\t", racer->control },
        { "took\t", racer->took },
    };
    FILE* file = fopen(path, "r");
    char line[1024];
    while (file != NULL && fgets(line, sizeof(line), file) != NULL)
    {
        for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); i += 1)
        {
            const size_t length = strlen(fields[i].name);
            // A field's first line.
            if (strncmp(line, fields[i].name, length) == 0 && fields[i].value[0] == 0)
            {
                copy_text(fields[i].value, line + length, strcspn(line + length, "\n"));
            }
        }
    }
    if (file != NULL)
    {
        fclose(file);
    }
    return file != NULL;
}

static const char* or_nobody(const char* racer)
{
    return racer[0] != 0 ? racer : "nobody";
}

// Judges the race and writes its summary to `out`: whether nothing failed.
static bool race_judge(const char* directory, const char* attempt, const char* names, FILE* out)
{
    static Race race;
    race = (Race){ 0 };
    char assignment[1024];
    uint32_t controls_named = 0;
    race_names(&race, names, attempt, assignment, sizeof(assignment), &controls_named);
    fprintf(out, "## Claim race, attempt %s\n\nAssignment: %s\n\n", attempt, assignment[0] != 0 ? assignment : "none");
    fputs("| Racer | On time | Verdict | Took | Control upload |\n| ---: | --- | --- | --- | --- |\n", out);
    uint32_t racers = 0;
    uint32_t qualified = 0;
    uint32_t on_time = 0;
    uint32_t controls = 0;
    char pattern[PATH_MAX];
    snprintf(pattern, sizeof(pattern), "%s/race-%s-racer-*/outcomes", directory, attempt);
    glob_t found = { 0 };
    const bool any = glob(pattern, 0, NULL, &found) == 0;
    for (size_t i = 0; any && i < found.gl_pathc; i += 1)
    {
        Racer racer;
        if (read_racer(found.gl_pathv[i], &racer))
        {
            const bool qualifies = strcmp(racer.verdict, "qualified") == 0;
            const bool punctual = strcmp(racer.late, "0") == 0;
            racers += 1;
            qualified += qualifies;
            on_time += punctual;
            controls += strcmp(racer.control, "success") == 0;
            if (racer.took[0] != 0)
            {
                Held* held = race_item(&race, racer.took);
                if (held->taker[0] != 0)
                {
                    race_fail(&race, "item %s taken by racers %s and %s", held->item, held->taker, racer.racer);
                }
                copy_text(held->taker, racer.racer, strlen(racer.racer));
                if (strcmp(held->holder, racer.racer) != 0)
                {
                    race_fail(&race, "racer %s took item %s, assigned to %s", racer.racer, held->item, or_nobody(held->holder));
                }
                if (!qualifies)
                {
                    race_fail(&race, "racer %s took item %s without qualifying", racer.racer, held->item);
                }
            }
            fprintf(out, "| %s | %s | %s | %s | %s |\n", racer.racer, punctual ? "yes" : "no", racer.verdict, racer.took[0] != 0 ? racer.took : "nothing",
                    racer.control);
        }
    }
    globfree(&found);
    for (uint32_t i = 0; i < race.held_count; i += 1)
    {
        const Held* held = &race.held[i];
        if (held->holder[0] != 0 && strcmp(held->taker, held->holder) != 0)
        {
            race_fail(&race, "item %s, assigned to racer %s, taken by %s", held->item, held->holder, or_nobody(held->taker));
        }
    }
    if (race.assigned != (qualified < BUSTER_RACE_ITEMS ? qualified : BUSTER_RACE_ITEMS))
    {
        race_fail(&race, "%u items assigned, with %u racers qualifying", race.assigned, qualified);
    }
    if (racers != BUSTER_RACE_RACERS)
    {
        race_fail(&race, "%u of %u racers reported", racers, BUSTER_RACE_RACERS);
    }
    fprintf(out, "\n%u racers, %u on time, %u qualifying; %u items assigned.\n", racers, on_time, qualified, race.assigned);
    fprintf(out, "Control: %u of %u simultaneous uploads of one name succeeded, and the run has %u artifacts by that name.\n%s", controls, racers,
            controls_named, race.failures);
    if (controls > 1 || controls_named > 1)
    {
        printf("::notice title=Vector claim race::%u uploads of one name succeeded at once: an artifact name is no claim.\n", controls);
    }
    if (race.failure_count != 0)
    {
        printf("::error title=Vector claim race::%u failures, listed in the summary\n", race.failure_count);
    }
    return race.failure_count == 0;
}

static char* read_stream(FILE* file)
{
    size_t length = 0;
    size_t capacity = 65536;
    char* text = malloc(capacity);
    size_t got = 1;
    while (text != NULL && got != 0)
    {
        got = fread(text + length, 1, capacity - length - 1, file);
        length += got;
        if (length + 1 == capacity)
        {
            capacity *= 2;
            char* grown = realloc(text, capacity);
            if (grown == NULL)
            {
                free(text);
            }
            text = grown;
        }
    }
    if (text != NULL)
    {
        text[length] = 0;
    }
    return text;
}

static int judge(const char* directory, const char* attempt)
{
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/summary.md", directory);
    char* names = read_stream(stdin);
    FILE* out = names != NULL ? fopen(path, "w+") : NULL;
    int result = 1;
    if (out == NULL)
    {
        fprintf(stderr, "claim-race: can't read the names or write %s\n", path);
    }
    else
    {
        const bool passed = race_judge(directory, attempt, names, out);
        rewind(out);
        char* summary = read_stream(out);
        const char* step = getenv("GITHUB_STEP_SUMMARY");
        FILE* kept = step != NULL ? fopen(step, "a") : NULL;
        if (summary != NULL)
        {
            fputs(summary, stdout);
        }
        if (summary != NULL && kept != NULL)
        {
            fputs(summary, kept);
        }
        const bool written = summary != NULL && (kept == NULL || fclose(kept) == 0) && fclose(out) == 0;
        result = passed && written ? 0 : 1;
        free(summary);
    }
    free(names);
    return result;
}

// A race in a directory of its own: racers 1 to 16, of which the even ones up to 2 * `qualifying` qualify, and the
// assignment `names`; `took` has the item each racer took, by its number.
typedef struct RaceCase RaceCase;
struct RaceCase
{
    const char* what;
    const char* names;
    uint32_t racers;
    uint32_t qualifying;
    const char* took[BUSTER_RACE_RACERS + 1];
    // A text the summary must have, or null for a race that passes.
    const char* failure;
};

static int self_test(void)
{
    static const RaceCase cases[] = {
        { "each item to its racer", "x\nvector-O0-3-assign-1-r1x2-r2x4-r3x6-r4x8\nrace-3-control\nrace-3-control\n", 16, 8,
          { [2] = "r1", [4] = "r2", [6] = "r3", [8] = "r4" }, NULL },
        { "fewer qualify than items", "vector-O0-3-assign-1-r1x2-r2x4\n", 16, 2, { [2] = "r1", [4] = "r2" }, NULL },
        { "none qualifies", "vector-O0-3-assign-1\n", 16, 0, { NULL }, NULL },
        { "no assignment", "vector-O0-2-assign-1-r1x2\nvector-O0-3-assign-1-r1\n", 16, 0, { NULL }, "- FAILED: 0 assignments\n" },
        { "two assignments", "vector-O0-3-assign-1-r1x2\nvector-O0-3-assign-1\n", 16, 1, { [2] = "r1" }, "- FAILED: 2 assignments\n" },
        { "an item taken twice", "vector-O0-3-assign-1-r1x2-r2x4\n", 16, 2, { [2] = "r1", [4] = "r1" }, "- FAILED: item r1 taken by racers 2 and 4\n" },
        { "an item taken by another", "vector-O0-3-assign-1-r1x2-r2x4\n", 16, 2, { [2] = "r2", [4] = "r1" }, "- FAILED: racer 2 took item r2, assigned to 4\n" },
        { "an item nobody took", "vector-O0-3-assign-1-r1x2-r2x4\n", 16, 2, { [2] = "r1" }, "- FAILED: item r2, assigned to racer 4, taken by nobody\n" },
        { "an item without an assignment", "vector-O0-3-assign-1-r1x2\n", 16, 1, { [2] = "r1", [4] = "r9" }, "- FAILED: racer 4 took item r9, assigned to nobody\n" },
        { "a taker that didn't qualify", "vector-O0-3-assign-1-r1x3\n", 16, 1, { [3] = "r1" }, "- FAILED: racer 3 took item r1 without qualifying\n" },
        { "too few items assigned", "vector-O0-3-assign-1-r1x2\n", 16, 2, { [2] = "r1" }, "- FAILED: 1 items assigned, with 2 racers qualifying\n" },
        { "a racer that didn't report", "vector-O0-3-assign-1-r1x2\n", 15, 1, { [2] = "r1" }, "- FAILED: 15 of 16 racers reported\n" },
    };
    char work[] = "/tmp/claim-race.XXXXXX";
    uint32_t failures = mkdtemp(work) == NULL;
    fflush(stdout);
    // The cases' annotations are not this run's.
    const int kept = dup(STDOUT_FILENO);
    FILE* discarded = freopen("/dev/null", "w", stdout);
    for (size_t i = 0; failures == 0 && kept >= 0 && discarded != NULL && i < sizeof(cases) / sizeof(cases[0]); i += 1)
    {
        for (uint32_t racer = 1; racer <= BUSTER_RACE_RACERS; racer += 1)
        {
            char path[PATH_MAX];
            snprintf(path, sizeof(path), "%s/race-3-racer-%u", work, racer);
            mkdir(path, 0700);
            snprintf(path, sizeof(path), "%s/race-3-racer-%u/outcomes", work, racer);
            unlink(path);
            FILE* file = racer <= cases[i].racers ? fopen(path, "w") : NULL;
            if (file != NULL)
            {
                const bool qualifies = racer % 2 == 0 && racer <= 2 * cases[i].qualifying;
                fprintf(file, "racer\t%u\nrunner\tr\nverdict\t%s\nlate\t0\ncontrol\t%s\ntook\t%s\n", racer, qualifies ? "qualified" : "ineligible",
                        racer == 1 ? "success" : "failure", cases[i].took[racer] != NULL ? cases[i].took[racer] : "");
                fclose(file);
            }
        }
        char* summary = NULL;
        size_t size = 0;
        FILE* out = open_memstream(&summary, &size);
        const bool passed = out != NULL && race_judge(work, "3", cases[i].names, out);
        if (out != NULL)
        {
            fclose(out);
        }
        const bool expected = summary != NULL && passed == (cases[i].failure == NULL) &&
                              (cases[i].failure != NULL ? strstr(summary, cases[i].failure) != NULL : strstr(summary, "FAILED") == NULL);
        if (!expected)
        {
            failures += 1;
            fprintf(stderr, "claim-race --self-test: FAIL: %s:\n%s", cases[i].what, summary != NULL ? summary : "");
        }
        free(summary);
    }
    failures += kept < 0 || discarded == NULL;
    for (uint32_t racer = 1; racer <= BUSTER_RACE_RACERS; racer += 1)
    {
        char path[PATH_MAX];
        snprintf(path, sizeof(path), "%s/race-3-racer-%u/outcomes", work, racer);
        unlink(path);
        snprintf(path, sizeof(path), "%s/race-3-racer-%u", work, racer);
        rmdir(path);
    }
    rmdir(work);
    fflush(stdout);
    dup2(kept, STDOUT_FILENO);
    printf("claim-race --self-test: %zu races, %u failures\n", sizeof(cases) / sizeof(cases[0]), failures);
    return failures == 0 ? 0 : 1;
}

int main(int argc, char** argv)
{
    int result = 2;
    if (argc == 2 && strcmp(argv[1], "--self-test") == 0)
    {
        result = self_test();
    }
    else if (argc == 4 && strcmp(argv[1], "judge") == 0)
    {
        result = judge(argv[2], argv[3]);
    }
    else
    {
        fputs("usage: claim-race judge RACE ATTEMPT < ARTIFACT-NAMES | claim-race --self-test\n", stderr);
    }
    return result;
}
