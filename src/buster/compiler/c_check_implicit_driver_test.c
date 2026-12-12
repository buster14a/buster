// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Original source/option fixtures for implicit function declarations; Clang is an external diagnostic/ABI oracle.

static uint32_t check_test_implicit_count(const char* text, const char* part)
{
    uint32_t count = 0;
    for (const char* at = text; at != NULL && (at = strstr(at, part)) != NULL; at += strlen(part))
    {
        count += 1;
    }
    return count;
}

#include "c_check_implicit_library_test.c"

static void check_test_driver_implicit_system(CheckTest* test, const char* clang, const char* executable, const char* directory)
{
    static const struct
    {
        const char* standard;
        const char* first;
        const char* second;
        uint8_t pragma;
        bool user;
    } cases[] = {
        { "-std=gnu17", NULL, NULL, false, false },
        { "-std=gnu17", "-Wsystem-headers", NULL, false, false },
        { "-std=gnu89", "-Wimplicit-function-declaration", NULL, false, false },
        { "-std=gnu89", "-Wimplicit-function-declaration", "-Wsystem-headers", false, false },
        { "-std=gnu17", "-Wsystem-headers", "-Wno-implicit-function-declaration", false, false },
        { "-std=gnu17", "-Wsystem-headers", "-Wno-error=implicit", false, false },
        { "-std=gnu17", "-Wsystem-headers", "-Wno-system-headers", false, false },
        { "-std=gnu17", "-Wno-system-headers", "-Wsystem-headers", false, false },
        { "-std=gnu23", "-Wno-implicit-function-declaration", NULL, false, false },
        { "-std=gnu17", NULL, NULL, true, false },
        { "-std=gnu17", "-Wsystem-headers", NULL, true, false },
        { "-std=gnu17", NULL, NULL, false, true },
        { "-std=gnu89", "-Werror=implicit-function-declaration", "-w", false, true },
        { "-std=gnu89", "-w", NULL, true, true },
        { "-std=gnu17", "-w", NULL, true, true },
        { "-std=gnu17", "-Wsystem-headers", NULL, 2, false },
        { "-std=gnu17", "-Wsystem-headers", NULL, 3, false },
        { "-std=gnu89", "-Wsystem-headers", NULL, 4, false },
    };
    char header[512];
    char source[512];
    char objects[2][512];
    snprintf(header, sizeof(header), "%s/implicit-system.h", directory);
    snprintf(source, sizeof(source), "%s/implicit-system.c", directory);
    snprintf(objects[0], sizeof(objects[0]), "%s/implicit-system-scalar.o", directory);
    snprintf(objects[1], sizeof(objects[1]), "%s/implicit-system-vector.o", directory);
    for (uint32_t c = 0; c < BUSTER_ARRAY_LENGTH(cases); c += 1)
    {
        static const char* const pragmas[] = {
            "",
            "#pragma clang diagnostic error \"-Wimplicit-function-declaration\"\n",
            "#pragma clang diagnostic ignored \"-Wall\"\n",
            "#pragma clang diagnostic warning \"-Wall\"\n",
            "#pragma clang diagnostic error \"-Wall\"\n",
        };
        static const char system_only[] = "#include <implicit-system.h>\n";
        static const char user[] = "#include <implicit-system.h>\nint user_function(void){return user_missing(1);}\n";
        char body[256];
        const int body_length = snprintf(body, sizeof(body), "%sint system_function(void){return system_missing(1);}\n", pragmas[cases[c].pragma]);
        const char* unit = cases[c].user ? user : system_only;
        const bool written = body_length > 0 && (uint32_t)body_length < sizeof(body) &&
                             parse_test_write(header, body, (uint64_t)body_length) && parse_test_write(source, unit, strlen(unit));
        check_test_expect(test, written, "implicit system-header fixture is written");
        for (uint32_t mode = 0; written && mode < 2; mode += 1)
        {
            char* expected = NULL;
            char* arguments[18] = { (char*)clang, (char*)cases[c].standard, "-fno-caret-diagnostics", mode == 0 ? "-fsyntax-only" : "-c",
                                    source, "-o", objects[0], "-isystem", (char*)directory };
            uint32_t count = 9;
            if (cases[c].first != NULL)
            {
                arguments[count++] = (char*)cases[c].first;
            }
            if (cases[c].second != NULL)
            {
                arguments[count++] = (char*)cases[c].second;
            }
            const int oracle = check_test_driver_spawn(arguments, &expected);
            for (uint32_t scalar = 0; scalar < 2; scalar += 1)
            {
                char* actual = NULL;
                arguments[0] = (char*)executable;
                arguments[6] = objects[scalar];
                arguments[count] = scalar == 0 ? "--scalar" : NULL;
                arguments[count + 1] = NULL;
                unlink(objects[scalar]);
                const int status = check_test_driver_spawn(arguments, &actual);
                const bool same = expected != NULL && actual != NULL &&
                    check_test_implicit_count(expected, ": error:") == check_test_implicit_count(actual, ": error:") &&
                    check_test_implicit_count(expected, ": warning:") == check_test_implicit_count(actual, ": warning:") &&
                    check_test_implicit_count(expected, "system_missing") == check_test_implicit_count(actual, "system_missing") &&
                    check_test_implicit_count(expected, "user_missing") == check_test_implicit_count(actual, "user_missing");
                char description[160];
                snprintf(description, sizeof(description), "implicit system-header case %u %s %s agrees with Clang", c,
                         scalar == 0 ? "scalar" : "vector", mode == 0 ? "syntax" : "object");
                check_test_expect(test, oracle >= 0 && status == oracle && same, description);
                check_test_expect(test, mode == 0 || (access(objects[scalar], F_OK) == 0) == (status == 0),
                                  "implicit system-header policy controls object publication");
                free(actual);
            }
            if (mode != 0 && oracle == 0)
            {
                check_test_expect(test, check_test_driver_same_files(objects[0], objects[1]), "implicit system-header objects agree byte for byte");
            }
            free(expected);
            unlink(objects[0]);
            unlink(objects[1]);
        }
    }
    unlink(header);
    unlink(source);
}

static void check_test_driver_implicit(CheckTest* test, const char* clang, const char* executable, const char* directory)
{
    static const struct
    {
        const char* standard;
        const char* first;
        const char* second;
    } options[] = {
        { "-std=gnu17", NULL, NULL },
        { "-std=c99", NULL, NULL },
        { "-std=gnu17", "-Wno-error=implicit-function-declaration", NULL },
        { "-std=gnu17", "-Wno-implicit-function-declaration", NULL },
        { "-std=gnu17", "-Wno-implicit-function-declaration", "-Wno-error=implicit-function-declaration" },
        { "-std=gnu17", "-Wno-error=implicit-function-declaration", "-Werror" },
        { "-std=gnu17", "-Werror", "-Wno-error=implicit-function-declaration" },
        { "-std=gnu17", "-w", NULL },
        { "-std=gnu17", "-w", "-Wno-error=implicit-function-declaration" },
        { "-std=gnu17", "-Werror=implicit-function-declaration", NULL },
        { "-std=gnu89", NULL, NULL },
        { "-std=gnu89", "-Wimplicit-function-declaration", NULL },
        { "-std=gnu23", "-Wno-implicit-function-declaration", NULL },
        { "-std=gnu89", "-Wimplicit", NULL },
        { "-std=gnu89", "-Werror=implicit", NULL },
        { "-std=gnu17", "-Wno-implicit", NULL },
        { "-std=gnu17", "-Wno-error=implicit", NULL },
        { "-std=gnu17", "-Wno-implicit-function-declaration", "-Wimplicit-function-declaration" },
        { "-std=gnu17", "-Wno-implicit", "-Wimplicit-function-declaration" },
        { "-std=gnu17", "-Wimplicit-function-declaration", "-Wno-implicit" },
        { "-std=gnu17", "-Wimplicit", "-Wno-implicit-function-declaration" },
        { "-std=gnu17", "-Wno-implicit-function-declaration", "-Wimplicit" },
        { "-std=gnu17", "-Werror=implicit", "-Wno-error=implicit-function-declaration" },
        { "-std=gnu17", "-Wno-error=implicit-function-declaration", "-Werror=implicit" },
        { "-std=gnu17", "-Werror=implicit-function-declaration", "-Wno-error=implicit" },
        { "-std=gnu17", "-Wno-error=implicit", "-Werror=implicit-function-declaration" },
        { "-std=gnu17", "-Wno-all", NULL },
        { "-std=gnu17", "-Wall", "-Wno-all" },
        { "-std=gnu17", "-Wno-all", "-Wall" },
        { "-std=gnu17", "-Wno-everything", NULL },
        { "-std=gnu89", "-Weverything", NULL },
        { "-std=gnu17", "-Wno-implicit", "-Weverything" },
        { "-std=gnu89", "-Werror-implicit-function-declaration", NULL },
        { "-std=gnu17", "-Wno-error-implicit-function-declaration", NULL },
        { "-std=gnu17", "-Wno-error=all", NULL },
        { "-std=gnu89", "-Werror=all", NULL },
        { "-std=gnu89", "-Werror=implicit-function-declaration", "-w" },
        { "-std=gnu23", "-Wno-implicit", NULL },
        { "-std=gnu23", "-Wno-all", NULL },
    };
    static const char source[] = "int first(void);int second(void);\nint first(void){int x=missing(1);return x+missing(2);}\n"
        "int second(void){return missing(3);}\n";
    char path[512];
    char objects[2][512];
    snprintf(path, sizeof(path), "%s/implicit.c", directory);
    snprintf(objects[0], sizeof(objects[0]), "%s/implicit-scalar.o", directory);
    snprintf(objects[1], sizeof(objects[1]), "%s/implicit-vector.o", directory);
    const bool written = parse_test_write(path, source, sizeof(source) - 1);
    check_test_expect(test, written, "implicit function source fixture is written");
    for (uint32_t c = 0; written && c < BUSTER_ARRAY_LENGTH(options); c += 1)
    {
        for (uint32_t mode = 0; mode < 2; mode += 1)
        {
            char* expected = NULL;
            char* arguments[16] = { (char*)clang, (char*)options[c].standard, "-fno-caret-diagnostics", mode == 0 ? "-fsyntax-only" : "-c", path, "-o", objects[0] };
            uint32_t count = 7;
            if (options[c].first != NULL)
            {
                arguments[count++] = (char*)options[c].first;
            }
            if (options[c].second != NULL)
            {
                arguments[count++] = (char*)options[c].second;
            }
            const int oracle = check_test_driver_spawn(arguments, &expected);
            for (uint32_t scalar = 0; scalar < 2; scalar += 1)
            {
                char* actual = NULL;
                arguments[0] = (char*)executable;
                arguments[6] = objects[scalar];
                arguments[count] = scalar == 0 ? "--scalar" : NULL;
                arguments[count + 1] = NULL;
                unlink(objects[scalar]);
                const int status = check_test_driver_spawn(arguments, &actual);
                const char* message = options[c].standard[8] == '2' ? "use of undeclared identifier 'missing'" :
                                      options[c].standard[8] == '8' ? "implicit declaration of function 'missing'" : "call to undeclared function 'missing'";
                const bool same = expected != NULL && actual != NULL &&
                    check_test_implicit_count(expected, ": error:") == check_test_implicit_count(actual, ": error:") &&
                    check_test_implicit_count(expected, ": warning:") == check_test_implicit_count(actual, ": warning:") &&
                    check_test_implicit_count(expected, message) == check_test_implicit_count(actual, message);
                char description[160];
                snprintf(description, sizeof(description), "implicit function option case %u %s %s agrees with Clang", c,
                         scalar == 0 ? "scalar" : "vector", mode == 0 ? "syntax" : "object");
                check_test_expect(test, oracle >= 0 && oracle == status && same, description);
                check_test_expect(test, mode == 0 || (access(objects[scalar], F_OK) == 0) == (status == 0),
                                  "implicit function diagnostic controls object publication");
                free(actual);
            }
            if (mode != 0 && oracle == 0)
            {
                check_test_expect(test, check_test_driver_same_files(objects[0], objects[1]), "implicit function objects agree byte for byte");
            }
            free(expected);
            unlink(objects[0]);
            unlink(objects[1]);
        }
    }
    unlink(path);
    // An unknown builtin's call is an implicit declaration, as clang's, which check_test_driver_unknown_builtins compares.
    static const char* const ordinary[] = {
        "int f(void){return (missing)(1);}\n",
        "int f(void){return missing;}\n",
    };
    for (uint32_t c = 0; c < BUSTER_ARRAY_LENGTH(ordinary); c += 1)
    {
        const bool ready = parse_test_write(path, ordinary[c], strlen(ordinary[c]));
        for (uint32_t scalar = 0; ready && scalar < 2; scalar += 1)
        {
            char* actual = NULL;
            char* arguments[] = { (char*)executable, "-Wno-implicit-function-declaration", "-fsyntax-only", path,
                                  scalar != 0 ? "--scalar" : NULL, NULL };
            const int status = check_test_driver_spawn(arguments, &actual);
            check_test_expect(test, status == 1 && actual != NULL && strstr(actual, "implicit function") == NULL &&
                                    strstr(actual, "implicit-function-declaration") == NULL,
                              "non-direct callees and ordinary identifiers remain hard errors");
            free(actual);
        }
    }
    unlink(path);
    static const char native[] = "int before(int n){return convert((float)n,(unsigned char)9);}\n"
        "int convert(double d,int v){return (int)(d*7)+v;}\nint main(void){return before(4)==37?0:1;}\n";
    const bool native_written = parse_test_write(path, native, sizeof(native) - 1);
    for (uint32_t path_index = 0; native_written && path_index < 3; path_index += 1)
    {
        char* diagnostics = NULL;
        char* arguments[] = { (char*)(path_index == 0 ? clang : executable), "-std=gnu17", "-Wno-implicit-function-declaration", path,
                              "-o", objects[0], path_index == 2 ? "--scalar" : NULL, NULL };
        const int status = check_test_driver_spawn(arguments, &diagnostics);
        check_test_expect(test, status == 0, "implicit function caller/callee with default float and integer promotions links");
        free(diagnostics);
        if (status == 0)
        {
            char* run[] = { objects[0], NULL };
            diagnostics = NULL;
            check_test_expect(test, check_test_driver_spawn(run, &diagnostics) == 0, "implicit promoted arguments execute as Clang's build");
            free(diagnostics);
        }
        unlink(objects[0]);
    }
    unlink(path);
    check_test_driver_implicit_system(test, clang, executable, directory);
    check_test_driver_implicit_library(test, clang, executable, directory);
}

// Whether `text[0..length)` holds `needle`, whose length is passed: the filtered diagnostic lines need no copy.
static bool check_test_driver_common_contains(const char* text, size_t length, const char* needle)
{
    const size_t wanted = strlen(needle);
    bool found = false;
    for (size_t at = 0; !found && at + wanted <= length; at += 1)
    {
        found = memcmp(text + at, needle, wanted) == 0;
    }
    return found;
}

// The diagnostics of #823's common warnings, line for line against Clang's, with the group and -Werror policy.
// Whether every diagnostic line fit: a cut line or a dropped one could hide a difference, so a filter that ran
// out of room fails the comparison rather than comparing the shared prefix.
static bool check_test_driver_common_output(const char* text, char* filtered, size_t capacity)
{
    size_t used = 0;
    bool complete = capacity != 0;
    if (complete)
    {
        filtered[0] = 0;
    }
    for (const char* at = text; complete && at != NULL && *at != 0;)
    {
        const char* end = strchr(at, '\n');
        end = end != NULL ? end : at + strlen(at);
        const size_t length = (size_t)(end - at);
        const bool diagnostic = check_test_driver_common_contains(at, length, ": warning: ") ||
                                check_test_driver_common_contains(at, length, ": error: ") ||
                                check_test_driver_common_contains(at, length, ": note: ");
        // A copied line needs room for its newline and the terminator, so two slots must stay free.
        complete = !diagnostic || length + 2 <= capacity - used;
        if (diagnostic && complete)
        {
            memcpy(filtered + used, at, length);
            used += length;
            filtered[used++] = '\n';
            filtered[used] = 0;
        }
        at = *end != 0 ? end + 1 : end;
    }
    return complete;
}

// Each of the common warnings' scratch allocations, failed in turn (BUSTER_TEST_COMMON_WARNING_FAIL_AT), fails the unit
// with the capacity's fatal error instead of exiting cleanly with fewer warnings; once the index passes every
// allocation the unit checks as it does unconstrained. The source reaches each pass: switches, the expression
// walk, dangling else, -Wuninitialized, a conditional format's growing leaf worklist and the selections' ranges (#1360).
static void check_test_driver_common_exhaustion(CheckTest* test, const char* executable, const char* directory)
{
    static const char source[] =
        "int printf(const char *, ...);\n"
        "enum E { EA, EB, EC, ED, EE };\n"
        "int f(enum E e, int c, int d) { int u; switch (e) { case EA: return 1; } if (c) if (d) return u; else return 2;\n"
        "    printf(c ? (d ? (c ? (d ? (c ? (d ? (c ? (d ? (c ? (d ? (c ? (d ? (c ? (d ? (c ? (d ? (c ? (d ? \"%d\""
        " : \"%s\") : \"%s\") : \"%s\") : \"%s\") : \"%s\") : \"%s\") : \"%s\") : \"%s\") : \"%s\")"
        " : \"%s\") : \"%s\") : \"%s\") : \"%s\") : \"%s\") : \"%s\") : \"%s\") : \"%s\") : \"%s\", 1);\n"
        "    return c == 0 ? 1 / 0 : (c = c); }\n"
        "int s(int c) { return _Generic(c, int: 1, default: 0) + __extension__ c; }\n";
    char path[512];
    snprintf(path, sizeof(path), "%s/common-warnings-exhaustion.c", directory);
    const bool written = parse_test_write(path, source, strlen(source));
    check_test_expect(test, written, "common warning exhaustion fixture is written");
    for (uint32_t mode = 0; written && mode < 2; mode += 1)
    {
        char* arguments[] = { (char*)executable, "-std=gnu17", "-fsyntax-only", "-Wall", path, mode == 0 ? (char*)"--scalar" : NULL, NULL };
        char* unconstrained = NULL;
        const int clean = check_test_driver_spawn(arguments, &unconstrained);
        uint32_t failures = 0;
        bool reported = true;
        bool completed = false;
        for (uint32_t at = 0; !completed && at < 4096; at += 1)
        {
            char index[16];
            snprintf(index, sizeof(index), "%u", at);
            char* text = NULL;
            const int status = setenv("BUSTER_TEST_COMMON_WARNING_FAIL_AT", index, 1) == 0 ? check_test_driver_spawn(arguments, &text) : -1;
            const bool exhausted = text != NULL && strstr(text, "fatal error: common warning capacity exhausted") != NULL;
            // Past the last allocation, the run is the unconstrained one: exit status and every byte of output.
            completed = !exhausted && status == clean && text != NULL && unconstrained != NULL && strcmp(text, unconstrained) == 0;
            reported = reported && (completed || (exhausted && status == 1));
            failures += exhausted;
            free(text);
        }
        unsetenv("BUSTER_TEST_COMMON_WARNING_FAIL_AT");
        free(unconstrained);
        check_test_expect(test, clean == 0, mode == 0 ? "common warning exhaustion fixture checks unconstrained in the scalar path"
                                                       : "common warning exhaustion fixture checks unconstrained in the vector path");
        check_test_expect(test, reported && completed && failures >= 8,
                          mode == 0 ? "every common warning scratch failure fails the unit in the scalar path"
                                    : "every common warning scratch failure fails the unit in the vector path");
    }
    unlink(path);
}

// #1349's direct reading of a self-read candidate: an identifier spelled `name` whose previous token is not `.` or `->`.
static uint32_t check_test_common_candidate_reference(const uint8_t* kinds, const uint32_t* names, uint32_t name, uint32_t begin, uint32_t end)
{
    uint32_t result = end;
    for (uint32_t at = end; at > begin; at -= 1)
    {
        const uint32_t token = at - 1;
        const uint8_t before = token > 0 ? kinds[token - 1] : PARSE_KIND_COMMA;
        if (kinds[token] == PARSE_KIND_IDENTIFIER && names[token] == name && before != PARSE_KIND_PERIOD && before != PARSE_KIND_ARROW)
        {
            result = token;
        }
    }
    return result;
}

// check_common_self_candidate's AVX-512 blocks against the direct reading, on random streams that end at a protected
// page: every start and end near the tail, block edges, members across a block edge, and walks of
// every candidate the way the brace scan takes them.
static void check_test_common_self_candidates(CheckTest* test)
{
    static const uint8_t alphabet[] = { PARSE_KIND_IDENTIFIER, PARSE_KIND_IDENTIFIER, PARSE_KIND_IDENTIFIER, PARSE_KIND_PERIOD,
                                        PARSE_KIND_ARROW, PARSE_KIND_COMMA, PARSE_KIND_NUMBER, PARSE_KIND_L_BRACE };
    enum { capacity = 640 };
    const uint64_t page = (uint64_t)sysconf(_SC_PAGESIZE);
    uint8_t* kind_map = mmap(NULL, page * 2, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    uint8_t* name_map = mmap(NULL, page * 2, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    bool ready = kind_map != MAP_FAILED && name_map != MAP_FAILED && page >= capacity * sizeof(uint32_t);
    ready = ready && mprotect(kind_map + page, page, PROT_NONE) == 0 && mprotect(name_map + page, page, PROT_NONE) == 0;
    check_test_expect(test, ready, "self-read candidates have protected kind and name tails");
    const uint32_t name = 7;
    bool same = true;
    bool walked = true;
    uint64_t found = 0;
    for (uint32_t trial = 0; ready && trial < 2000; trial += 1)
    {
        const uint32_t length = 1 + check_test_random(test) % (trial % 3 == 0 ? 140 : capacity);
        uint8_t* kinds = kind_map + page - length;
        uint32_t* names = (uint32_t*)(name_map + page) - length;
        // Sparse trials leave whole blocks without a candidate; dense ones put several in a block.
        const uint32_t odds = trial % 4 == 0 ? 96 : 3;
        for (uint32_t at = 0; at < length; at += 1)
        {
            kinds[at] = alphabet[check_test_random(test) % BUSTER_ARRAY_LENGTH(alphabet)];
            names[at] = kinds[at] != PARSE_KIND_IDENTIFIER ? 0 : check_test_random(test) % odds == 0 ? name : 5 + check_test_random(test) % 2;
        }
        for (uint32_t query = 0; same && query < 24; query += 1)
        {
            const uint32_t edge = 64 * (check_test_random(test) % (length / 64 + 1));
            uint32_t begin = query % 3 == 0 ? edge : check_test_random(test) % (length + 1);
            begin = begin + query % 2 <= length ? begin + query % 2 : begin;
            const uint32_t end = query % 4 == 0 ? length : begin + check_test_random(test) % (length - begin + 1);
            const uint32_t expected = check_test_common_candidate_reference(kinds, names, name, begin, end);
            same = check_common_self_candidate(kinds, names, name, begin, end) == expected;
        }
        uint32_t vector_count = 0;
        uint32_t reference_count = 0;
        uint64_t vector_sum = 0;
        uint64_t reference_sum = 0;
        for (uint32_t at = check_common_self_candidate(kinds, names, name, 0, length); at < length;
             at = check_common_self_candidate(kinds, names, name, at + 1, length))
        {
            vector_count += 1;
            vector_sum += (uint64_t)at * 2654435761u + vector_count;
        }
        for (uint32_t at = check_test_common_candidate_reference(kinds, names, name, 0, length); at < length;
             at = check_test_common_candidate_reference(kinds, names, name, at + 1, length))
        {
            reference_count += 1;
            reference_sum += (uint64_t)at * 2654435761u + reference_count;
        }
        walked = walked && vector_count == reference_count && vector_sum == reference_sum;
        found += vector_count;
    }
    // A member's name straddling a block edge: `.` is lane 63 of the first block and the name lane 0 of the next.
    bool carried = ready;
    if (ready)
    {
        uint8_t* kinds = kind_map + page - 130;
        uint32_t* names = (uint32_t*)(name_map + page) - 130;
        memset(kinds, PARSE_KIND_COMMA, 130);
        memset(names, 0, 130 * sizeof(uint32_t));
        kinds[63] = PARSE_KIND_PERIOD;
        kinds[64] = PARSE_KIND_IDENTIFIER;
        names[64] = name;
        kinds[127] = PARSE_KIND_ARROW;
        kinds[128] = PARSE_KIND_IDENTIFIER;
        names[128] = name;
        kinds[129] = PARSE_KIND_IDENTIFIER;
        names[129] = name;
        for (uint32_t begin = 0; carried && begin <= 130; begin += 1)
        {
            const uint32_t expected = begin <= 129 ? 129 : 130;
            carried = check_common_self_candidate(kinds, names, name, begin, 130) == expected;
        }
    }
    check_test_expect(test, same, "self-read candidates: the SIMD blocks and the direct reading agree on every range");
    check_test_expect(test, walked && found > 1000, "self-read candidates: the walk visits the direct reading's candidates");
    check_test_expect(test, carried, "self-read candidates: a member operator before a block edge carries into the next block");
    if (kind_map != MAP_FAILED)
    {
        munmap(kind_map, page * 2);
    }
    if (name_map != MAP_FAILED)
    {
        munmap(name_map, page * 2);
    }
}

// check_common_sizeof_operand's memoized climbs against the plain climb, on random parent forests (each parent after
// its token, or a root by itself, by BUSTER_CHECK_NONE or out of range) and on random functional graphs with cycles.
// The queries share one memo in a random order, as a unit's brace scans do, and every memoized answer is the plain one.
static void check_test_common_sizeof_memo(CheckTest* test)
{
    enum { capacity = 700 };
    uint8_t roles[capacity];
    uint32_t parents[capacity];
    uint8_t known[capacity];
    bool same = true;
    bool memoized = true;
    uint32_t inside = 0;
    uint32_t outside = 0;
    for (uint32_t trial = 0; trial < 600; trial += 1)
    {
        const uint32_t count = 1 + check_test_random(test) % capacity;
        const bool cyclic = trial % 5 == 4;
        const uint32_t reach = trial % 3 == 0 ? 3 : 48;
        for (uint32_t t = 0; t < count; t += 1)
        {
            const uint32_t pick = check_test_random(test) % 24;
            const uint32_t room = count - t - 1;
            if (cyclic)
            {
                parents[t] = pick == 0 ? t : check_test_random(test) % count;
            }
            else if (room == 0 || pick == 0)
            {
                parents[t] = t;
            }
            else if (pick == 1)
            {
                parents[t] = BUSTER_CHECK_NONE;
            }
            else if (pick == 2)
            {
                parents[t] = count + check_test_random(test) % 4;
            }
            else
            {
                parents[t] = t + 1 + check_test_random(test) % (room < reach ? room : reach);
            }
            const uint32_t role = check_test_random(test) % (trial % 2 == 0 ? 20 : 120);
            roles[t] = role == 0 ? PARSE_ROLE_OPEN_SIZEOF : role == 1 ? PARSE_ROLE_CLOSE_SIZEOF : (uint8_t)(role % PARSE_ROLE_COUNT);
        }
        memset(known, 0, count);
        for (uint32_t query = 0; same && query < count * 2; query += 1)
        {
            const uint32_t token = check_test_random(test) % (count + 2);
            const bool plain = check_common_sizeof_operand(roles, parents, count, NULL, token);
            same = check_common_sizeof_operand(roles, parents, count, known, token) == plain;
            inside += plain;
            outside += !plain;
        }
        for (uint32_t t = 0; memoized && t < count; t += 1)
        {
            const bool plain = check_common_sizeof_operand(roles, parents, count, NULL, t);
            memoized = known[t] == 0 || known[t] == (plain ? 2 : 1);
        }
    }
    check_test_expect(test, same, "sizeof operands: memoized climbs answer as the plain climb on forests and cycles");
    check_test_expect(test, memoized && inside > 1000 && outside > 1000, "sizeof operands: every memoized answer is the plain climb's");
}

// Empty-body checking keeps deferred history untouched when no enabled candidate needs a macro's position: a unit
// without an empty body, a following file-spelled statement with a later macro operand, and -w's macro body (#1339).
static void check_test_common_empty_history(CheckTest* test)
{
    static const char* const sources[] =
    {
        "#define VALUE 1\nint f(int x) { return x + VALUE; }\n",
        "#define VALUE 1\nint f(int x) {\n  while (x--);\n  x += VALUE;\n  return x;\n}\n",
        "#define BODY(x) ((void)0)\nvoid f(int x) {\n  while (x--);\n    BODY(x);\n}\n",
    };
    for (uint32_t c = 0; c < BUSTER_ARRAY_LENGTH(sources); c += 1)
    {
        for (uint32_t path = 0; path < 2; path += 1)
        {
            static InternTable identifiers;
            static Preprocessor pp;
            static Parser parser;
            const PPOptions preprocessing =
            {
                .language =
                {
                    .standard = 2017,
                    .gnu = true,
                },
                .no_standard_includes = true,
                .quiet = true,
                .defer_history = true,
                .scalar = path != 0,
                .suppress_warnings = c == 2,
            };
            const ParseOptions parsing =
            {
                .scalar = path != 0,
            };
            const CheckInput input =
            {
                0,
            };
            Arena scratch = arena_reserve(UINT64_C(1) << 20);
            const bool ready = scratch.base != NULL && intern_initialize(&identifiers) && pp_initialize(&pp, &preprocessing, &identifiers) &&
                               parse_initialize(&parser, &parsing, preprocessing.language) &&
                               pp_run_source(&pp, "empty-history.c", (const uint8_t*)sources[c], (uint32_t)strlen(sources[c])) &&
                               parse_translation_unit(&parser, &pp);
            check_test_expect(test, ready && pp.history_deferred, "empty-body source reaches checking with deferred history");
            if (ready)
            {
                check_common_empty_bodies(&parser, &pp, &input, &scratch);
            }
            check_test_expect(test, ready && pp.history_deferred && pp.warnings == 0 && !pp.fatal,
                              "empty-body checking leaves file-spelled positions without a history replay");
            parse_release(&parser);
            pp_release(&pp);
            intern_release(&identifiers);
            arena_release(&scratch);
        }
    }
}

// Unknown builtins (#2121): a `__builtin_` name no clang builtin row has in the language mode, __builtin_c23_va_start's
// before C23 among them, called directly, is clang's implicit declaration with its DefaultError "use of unknown builtin"
// in every mode before C23 (and its typo correction), and an undeclared identifier in C23. Whole diagnostic lines and
// the status against clang's, by both paths, under the implicit-function group's options.
static void check_test_driver_unknown_builtins(CheckTest* test, const char* clang, const char* executable, const char* directory)
{
    static const char* const sources[] =
    {
        "int __builtin_fox(int);\n"
        "int a(void) { return __builtin_foo(1) + __builtin_foo(2); }\n"
        "int b(void) { return __builtin_foo(3); }\n"
        "int c(void) { int (*p)() = __builtin_bar; return (__builtin_baz)(1); }\n"
        "void d(void) { __builtin_arm_nop(); int n = sizeof(__builtin_qux(1)); }\n",
        "void g(int n, ...) { __builtin_va_list ap; __builtin_c23_va_start(ap, 1, 2); }\n"
        "void h(int n, ...) { __builtin_va_list ap; __builtin_c23_va_start(ap); __builtin_c23_va_start(ap, n); int x = __builtin_c23_va_start; }\n",
        // Without FILE the explicit spelling uses the same implicit declaration policy as any unknown builtin.
        // A call in a later scope can diagnose the declaration again. The missing-header warning occurs once per name.
        "void a(void* p) { fprintf(p, \"x\"); __builtin_fprintf(p, \"y\"); __builtin_fprintf(p, \"z\"); }\n"
        "int b(void* p) { return sizeof(__builtin_fprintf(p, \"x\")); }\n"
        "typedef struct Stream FILE;\n"
        "int c(FILE* p) { return __builtin_fprintf(p, \"x\"); }\n",
        // In C23 a missing FILE builtin never became a declaration that could correct a later name.
        "void a(void* p) { __builtin_fprintf(p, \"x\"); }\n"
        "void b(void* p) { __builtin_fwrite(\"x\", 1, 1, p); }\n"
        "typedef struct Stream FILE;\n"
        "void c(FILE* p) { __builtin_fprintf(p, \"x\"); }\n"
        "void d(FILE* p) { __builtin_fprintg(p, \"x\"); }\n",
    };
    static const char* const options[][2] =
    {
        { "-std=gnu17", NULL },
        { "-std=gnu89", NULL },
        { "-std=gnu23", NULL },
        { "-std=gnu17", "-Wno-implicit-function-declaration" },
        { "-std=gnu89", "-Wno-error=implicit-function-declaration" },
        { "-std=gnu89", "-Wimplicit-function-declaration" },
        { "-std=gnu17", "-Wno-builtin-requires-header" },
        { "-std=gnu17", "-Werror" },
        { "-std=gnu89", "-w" },
    };
    char path[512];
    snprintf(path, sizeof(path), "%s/unknown-builtins.c", directory);
    for (uint32_t s = 0; s < BUSTER_ARRAY_LENGTH(sources); s += 1)
    {
        const bool written = parse_test_write(path, sources[s], strlen(sources[s]));
        check_test_expect(test, written, "unknown builtins: the source is written");
        for (uint32_t o = 0; written && o < BUSTER_ARRAY_LENGTH(options); o += 1)
        {
            char* reference[] = { (char*)clang, (char*)options[o][0], "-fsyntax-only", "-fno-caret-diagnostics", "-fno-color-diagnostics", path,
                                  (char*)options[o][1], NULL };
            char* expected = NULL;
            const int oracle = check_test_driver_spawn(reference, &expected);
            static char wanted[8192];
            const bool wanted_fits = check_test_driver_common_output(expected, wanted, sizeof(wanted));
            free(expected);
            for (uint32_t scalar = 0; scalar < 2; scalar += 1)
            {
                char* arguments[] = { (char*)executable, (char*)options[o][0], "-fsyntax-only", path, scalar != 0 ? "--scalar" : (char*)options[o][1],
                                      scalar != 0 ? (char*)options[o][1] : NULL, NULL };
                char* text = NULL;
                const int status = check_test_driver_spawn(arguments, &text);
                static char got[8192];
                const bool got_fits = check_test_driver_common_output(text, got, sizeof(got));
                free(text);
                char description[20480];
                snprintf(description, sizeof(description), "unknown builtins, source %u, %s %s, by the %s path: clang's\n%sagainst\n%s", s, options[o][0],
                         options[o][1] != NULL ? options[o][1] : "", scalar != 0 ? "scalar" : "vector", wanted, got);
                check_test_expect(test, oracle >= 0 && status == oracle && wanted_fits && got_fits && strcmp(wanted, got) == 0, description);
            }
        }
    }
    unlink(path);
}

#include "c_check_inner_roots_test.c"

// Each warning has a unit of its own so another warning cannot force the fast paths to fall back for it.
static void check_test_driver_default_warning_paths(CheckTest* test, const char* clang, const char* executable, const char* directory)
{
    static const char* const sources[] =
    {
        "int f(int x) { switch (x) { case 3000000000: return 1; } return 0; }\n",
        "int f(unsigned char x) { switch (x) { case 300: return 1; } return 0; }\n"
        "int g(short x) { switch (x) { case 40000: case -40000: return 2; } return 0; }\n"
        "int h(int x) { switch (x) { case 0x100000000L: return 1; } return 0; }\n",
        "int f(void) { int a[2]; return sizeof(a) / sizeof(char *); }\n",
        "int f(int *p) { return sizeof(p) / sizeof(*p); }\n",
        "int f(long *p) { return sizeof p / sizeof p[0]; }\n",
        "int f(int x) { return (x < 0) < 0; }\n"
        "int g(int x) { return (x == 1) > 1; }\n"
        "int h(int x, int y) { return (x && y) < 0; }\n"
        "int j(_Bool x) { return x > 1; }\n",
        "void *memset(void *, int, unsigned long);\n"
        "void f(int *p) { memset(p, sizeof *p, 0); memset(p, 1, (0)); memset(p, (0), 0); }\n",
        "void f(int *p) { __builtin_memset(p, sizeof *p, 0); }\n",
        "void main(void) {}\n",
        "int f(char *p) { return p == '\\0'; }\n",
        "int f(void) { return 2 ^ 8; }\n",
        "int value = 2 ^ 8;\n",
        "int f(int x) { switch (x) { case 3000000000: return 1; } return 0; }\n"
        "int g(void) { int a[2]; return sizeof a / sizeof(char *); }\n"
        "int h(_Bool x) { return x > 1; }\n",
        "int f(int *p, int x) { int a[2]; return sizeof a / sizeof a[0] + sizeof p / (sizeof *p) + ((x < 0) > 0); }\n"
        "int g(char *p) { return p == 0 || p == ('\\0'); }\n"
        "int h(void) { return 0x2 ^ 8; }\n"
        "int main(void) { return 0; }\n",
    };
    // A plain -c (the tape path's since #3820), --tape (the same), and --no-tape (the full pipeline alone).
    static const char* const modes[] = { NULL, "--tape", "--no-tape" };
    static const char* const options[] = { NULL, "-Werror", "-w" };
    char source[512];
    char object[512];
    snprintf(source, sizeof(source), "%s/default-warnings.c", directory);
    snprintf(object, sizeof(object), "%s/default-warnings.o", directory);
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(sources); i += 1)
    {
        const bool written = parse_test_write(source, sources[i], strlen(sources[i]));
        check_test_expect(test, written, "default warning fixture is written");
        for (uint32_t j = 0; written && j < BUSTER_ARRAY_LENGTH(options); j += 1)
        {
            char* expected = NULL;
            char* reference[] = { (char*)clang, "-std=gnu17", "-c", "-fno-caret-diagnostics", "-fno-color-diagnostics",
                                  source, "-o", object, (char*)options[j], NULL };
            unlink(object);
            const int oracle = check_test_driver_spawn(reference, &expected);
            char wanted[4096];
            const bool wanted_fits = check_test_driver_common_output(expected, wanted, sizeof(wanted));
            free(expected);
            for (uint32_t k = 0; k < BUSTER_ARRAY_LENGTH(modes); k += 1)
            {
                char* arguments[] = { (char*)executable, "-std=gnu17", "-c", "-fno-caret-diagnostics", source, "-o", object, NULL, NULL, NULL };
                uint32_t argc = 7;
                if (modes[k] != NULL)
                {
                    arguments[argc++] = (char*)modes[k];
                }
                arguments[argc] = (char*)options[j];
                unlink(object);
                char* actual = NULL;
                const int result = check_test_driver_spawn(arguments, &actual);
                char got[4096];
                const bool got_fits = check_test_driver_common_output(actual, got, sizeof(got));
                const bool emitted = access(object, F_OK) == 0;
                free(actual);
                const bool same = oracle >= 0 && result == oracle && emitted == (oracle == 0) && wanted_fits && got_fits && strcmp(wanted, got) == 0;
                check_test_expect(test, same, "default warning diagnostics, status and object publication agree with Clang");
                if (!same)
                {
                    fprintf(stderr, "default warning fixture %u, %s %s\nClang (%d):\n%s\nBuster (%d):\n%s\n", i,
                            modes[k] != NULL ? modes[k] : "-c", options[j] != NULL ? options[j] : "", oracle, wanted, result, got);
                }
            }
        }
    }
    unlink(object);
    unlink(source);
}

static void check_test_driver_common_warnings(CheckTest* test, const char* clang, const char* executable, const char* directory)
{
    check_test_common_self_candidates(test);
    check_test_common_sizeof_memo(test);
    check_test_common_empty_history(test);
    check_test_driver_inner_roots(test, clang, executable);
    check_test_driver_default_warning_paths(test, clang, executable, directory);
    static const char defaults[] =
        "#include <stdio.h>\n#include <string.h>\nenum E { A, B, C };\n"
        "int *f(void) { int a = 1; return &a; }\n"
        "void g(void) { printf(\"%d\\n\", \"str\"); }\n"
        "int h(int x) { if (x) return 1; }\n"
        "void i(int x) { if (x = 2) {} }\n"
        "int j(void) { int x = 1 << 40; return x; }\n"
        "int k(int x) { return x / 0; }\n"
        "char l(void) { char c = 300; return c; }\n"
        "int m(int x) { x == 1; return 0; }\n"
        "int n(int x) { return !x == 1; }\n"
        "int o(void) { int a[3]; return a[5]; }\n"
        "int p(int *a, unsigned *b) { a = b; return 0; }\n";
    static const char wall[] =
        "#include <stdio.h>\nenum E { A, B, C };\n"
        "static int unused_function(void) { return 0; }\n"
        "int a(void) { int unused; return 0; }\n"
        "int b(void) { int x; return x; }\n"
        "int c(enum E e) { switch (e) { case A: return 1; } return 0; }\n"
        "int d(int x, int y) { if (x) if (y) return 1; else return 2; return 0; }\n"
        "int e(int a, int b, int c) { return a & b == c; }\n"
        "int f(int x) { x = x; return x; }\n"
        "int h(int x) { if (x); return 0; }\n"
        "void j(const char *s) { printf(s); }\n";
    static const char extra[] =
        "int f(int unused) { return 0; }\n"
        "int g(int x, unsigned y) { return x < y; }\n";
    static const char clean[] =
        "int f(int x) { return x + 1; }\n"
        "static int g(void) { return 2; }\n"
        "int h(void) { return g(); }\n";
    static const char promoted[] = "int f(int x) { if (x = 1) return 1; return 0; }\n";
    static const char unused_function[] = "static int f(void) { return 0; }\n";
    static const char unused_const[] = "static const int unused_const = 3;\n";
    static const char uninit_contexts[] =
        "int a(void) { int x; return sizeof x; }\n"
        "int b(void) { int x; return (void)x, 1; }\n"
        "int c(void) { int x; return 1 || x; }\n"
        "int d(void) { int x; return 0 ? x : 1; }\n"
        "int e(void) { int x; return 1 ? 1 : x; }\n"
        "int f(void) { int x; int y = x; return y; }\n"
        "int g(void) { int x; x++; return x; }\n"
        "int h(void) { int x; x += 1; return x; }\n"
        "int i(void) { int x; x = x + 1; return x; }\n";
    static const char format_wide[] =
        "#include <stdio.h>\n#include <wchar.h>\n"
        "void f(void) { printf(\"%ls\\n\", L\"x\"); }\n"
        "void g(void) { printf(\"%lc\\n\", (wint_t)L'x'); }\n";
    static const char switch_alias[] =
        "enum E { A = 1, B = 1, C = 2 };\n"
        "int f(enum E e) { switch (e) { case A: return 1; case C: return 2; } return 0; }\n"
        "int g(enum E e) { switch (e) { case 3 ... 5: return 3; case 7: default: return 7; } }\n";
    static const char sign_zero[] =
        "int a(int i) { return i < 0u; }\n"
        "int b(int i) { return i >= 0u; }\n"
        "int c(int i) { return 0u <= i; }\n"
        "int d(int i) { return 0u > i; }\n"
        "int e(int x) { return x <= 0u; }\n"
        "int f(int x) { return x > 0u; }\n"
        "int g(int x) { return 0u < x; }\n"
        "int h(int x) { return 0u >= x; }\n";
    static const char array_shapes[] =
        "struct S { int a[3]; };\n"
        "int f(struct S *s) { return s->a[5]; }\n"
        "int g(struct S s) { return s.a[5]; }\n"
        "int h(void) { int b[2][3]; return b[1][5]; }\n";
    static const char unused_chains[] =
        "static int f(void);\n"
        "static int f(void) { return 1; }\n"
        "static int g(void);\n"
        "static int g(void);\n"
        "static int x;\n"
        "int h(void) { int x = 1; return x; }\n";
    static const char unused_values[] =
        "int f(int x) { x; return 0; }\n"
        "int g(int x) { (x == 1); return 0; }\n"
        "int h(int x) { (void)x; return 0; }\n"
        "int i(int x) { x + 1; return 0; }\n";
    // A GNU statement expression's last statement is its value: unused only where the statement expression is.
    static const char statement_expressions[] =
        "int a(int x) { return ({ x; }); }\n"
        "int b(int x) { return ({ x, 1; }); }\n"
        "void c(int x) { ({ x; }); }\n"
        "int d(int x) { return ({ x; x + 1; }); }\n"
        "int e(int x) { int n = ({ if (x) x++; x; }); return n; }\n"
        "void f(int x) { (void)({ x; }); }\n"
        "int g(int x) { return ({ int y = x; ({ y; }); }) + ({ x; }); }\n"
        // A variable length array's sizeof, which evaluates its operand through a comma of the reader's own.
        "int h(int x) { int a[x + 1]; int n = 0; n += 1 + (int)sizeof a; return n + (int)sizeof(int[x]); }\n";
    static const char return_stack[] =
        "int *a(void) { int x[3]; return &x[0]; }\n"
        "struct S { int m; };\n"
        "int *c(void) { struct S s; return &s.m; }\n"
        // What a returned address goes through: kept by casts and pointer arithmetic, consumed by a dereference, a member
        // access, a subscript or a comparison.
        "int d(struct S s) { return (&s)->m; }\n"
        "int e(void) { int a[2] = { 0 }; return (&a[0])[1] + a[0]; }\n"
        "int f(int *p) { int x = 0; return &x == p; }\n"
        "int g(struct S s) { return *(&s.m); }\n"
        "int *h(void) { int x = 0; return &x + 1; }\n"
        "long i(void) { int x = 0; return (long)&x; }\n"
        "int *j(void) { int a[2]; return a; }\n"
        "int *k(int c) { int x = 0, y = 0; return c ? &x : &y; }\n"
        // A comma's left operand and a conditional's condition are not what is returned; its right operand and an arm are.
        "int *l(int *p) { int x; return (&x, p); }\n"
        "int *m(int *p) { int x; return &x ? p : p; }\n"
        "int *n(int *p) { int x; return (p, &x); }\n"
        "int *o(int c, int *p) { int x; return c ? &x : p; }\n"
        "int *q(int *p) { int x; return &x ?: p; }\n"
        "int *r(int c, int *p) { int x; return (c ? &x : p) ? p : p; }\n"
        "int *s(int *p) { int x; return (p, (&x, p)); }\n"
        "int *t(int c, int *p) { int x; return c ? p : (p, &x); }\n"
        "int *u(int *p) { int x; return (p, p, &x); }\n"
        "int *v(int *p) { int x; return (p, &x, p); }\n"
        "int *w(int *p) { int x; return &x, p; }\n"
        // A selection returns the arm it selects alone: not its controlling expression, nor an arm it does not select.
        "int *y(int *p) { int x; return _Generic(0, int: &x, default: p); }\n"
        "int *z(int *p) { int x; return _Generic(0, int: p, default: &x); }\n"
        "int *aa(int *p) { int x; return _Generic(&x, int *: p); }\n"
        "int *ab(int *p) { int x; return _Generic(0, int: (p, &x)); }\n"
        "int *ac(int *p) { int x; return __builtin_choose_expr(1, &x, p); }\n"
        "int *ad(int *p) { int x; return __builtin_choose_expr(0, &x, p); }\n"
        "int *ae(int *p) { int x; return _Generic(0, int: p, default: _Generic(0, int: &x)); }\n"
        // An __extension__ selects its operand, which it returns; a selection inside one or around one selects as alone.
        "int *af(int *p) { int x; return __extension__ &x; }\n"
        "int *ag(int *p) { int x; return _Generic(0, int: __extension__ p, default: __extension__ &x); }\n"
        "int *ah(int *p) { int x; return __extension__ _Generic(0, int: &x, default: p); }\n"
        "int *ai(int *p) { int x; return __builtin_choose_expr(1, _Generic(0, long: &x, default: p), &x); }\n";
    static const char generic_selection[] =
        "int a(void) { int x; return _Generic(1, int: x, default: 0); }\n"
        "int b(void) { int x; return _Generic(1, int: 0, default: x); }\n"
        "int c(void) { int x; return __builtin_choose_expr(1, 0, x); }\n"
        "int d(void) { int x; return __builtin_choose_expr(0, x, 0); }\n"
        // An __extension__ evaluates its operand (#1360); nested selections evaluate the arms they select alone.
        "int e(void) { int x; return __extension__ (x + 1); }\n"
        "int f(void) { int x; return _Generic(1, int: __extension__ 0, default: __extension__ x); }\n"
        "int g(void) { int x; return _Generic(1, int: _Generic(1L, long: 0, default: x), default: x); }\n"
        "int h(void) { int x; return __builtin_choose_expr(1, _Generic(1, int: x), x); }\n"
        "int i(void) { int x, y; return __extension__ _Generic(1, int: y, default: x); }\n"
        "int j(void) { int x; return __builtin_choose_expr(0, x, _Generic(x, int: 0)); }\n";
    // A marked K&R definition's parameter declarations take its mark as their context (#147,
    // check_input_availability_contexts); an unmarked one's keep their uses' warnings.
    static const char kr_deprecated[] =
        "typedef int D __attribute__((deprecated(\"old\")));\n"
        "__attribute__((deprecated)) int f(a) D a; { return a; }\n"
        "int g(b) D b; { return b; }\n"
        // A tag's use is diagnosed once for each of a K&R parameter declaration's declarators.
        "struct __attribute__((deprecated(\"t\"))) S { int m; };\nint h(c, e) struct S c, e; { return 0; }\n";
    static const char self_initialization[] =
        "int a(void) { int x = x; return x; }\n"
        "int b(void) { int x = x + 1; return x; }\n";
    static const char unused_but_set_parameters[] =
        "int a(int x) { x++; return 0; }\n"
        "int b(int x) { x += 1; return 0; }\n"
        "int c(int x) { x = 1; return 0; }\n";
    static const char empty_else_body[] =
        "int a(int x) { if (x); else x++; return 0; }\n"
        "int b(int x) { if (x); return 0; }\n";
    static const char empty_bodies[] =
        "int a(int x) { while (x) ; x++; return 0; }\n"
        "int b(int x)\n{\n    for (;;) ;\n    x++;\n    return 0;\n}\n"
        "int c(int x)\n{\n    while (x) ;\n        x++;\n    return 0;\n}\n"
        "int d(int x)\n{\n    while (x) ;\n    {\n        x++;\n    }\n    return 0;\n}\n"
        "int e(int x)\n{\n    if (x) ;\n    while (x) ;\n    return 0;\n}\n"
        "int f(int x)\n{\n    if (x)\n        while (x) ;\n    return 0;\n}\n"
        "int g(int x)\n{\n    while (x)\n        ;\n    return 0;\n}\n"
        "int h(int x)\n{\n    while (x) ;\n}\n"
        "int i(int x)\n{\n    while (x) ;\n      if (x) ;\n    return 0;\n}\n"
        "int j(int x)\n{\n    switch (x) {\n    case 1:\n        while (x) ;\n        break;\n    }\n    return 0;\n}\n";
    static const char empty_recovery[] =
        "void a(int c) {\n    for (; c;);\n    missing;\n}\n"
        "void b(int c) {\n    while (c);\n    ((bad));\n    c++;\n}\n"
        "void c(int n) {\n    for (; n;);\n    absent;\n        n++;\n}\n"
        "void d(int n) {\n    while (n);\n    nope;\n    { n++; }\n}\n"
        "void e(int n) {\n    while (n);\n        n();\n}\n"
        "void f(int n) {\n    while (n);\n    absent + (n / 0);\n}\n"
        "void g(int n) {\n    while (n);\n        n + absent;\n}\n"
        "void h(int n) {\n    while (n);\n        if (n) absent; else n++;\n}\n"
        "void i(int n) {\n    while (n);\n        if (n) absent;\n}\n";
    // #1339: the statement's invocation starts at the loop's column even when its body is defined farther right.
    // Keep quiet cases in their own unit: an earlier positive diagnostic would already have replayed the history.
    static const char empty_macro_bodies[] =
        "#define BODY(x) ((void)0)\n"
        "#define OBJECT ((void)0)\n"
        "#define NEST(x) BODY(x)\n"
        "#define CALL(x) consume(x)\n"
        "void consume(int);\n"
        "void a(int x) {\n  while (x--);\n  BODY(x);\n}\n"
        "void b(int x) {\n  for (; x; --x);\n  OBJECT;\n}\n"
        "void c(int x) {\n  while (x--);\n  NEST(x);\n}\n"
        "void d(int x) {\n  for (; x; --x);\n  CALL(x);\n}\n";
    // An argument-first expansion begins at the invocation's name, not at the argument's column. Forwarded
    // arguments and a paste follow the same outer invocation, while a non-macro expression remains a control.
    static const char empty_macro_arguments[] =
        "#define ID(x) x\n"
        "#define FORWARD(x) ID(x)\n"
        "#define JOIN(a, b) a##b\n"
        "void consume(int);\n"
        "void a(int x) {\n  while (x--);\n  ID(consume(x));\n}\n"
        "void b(int x) {\n  for (; x; --x);\n  FORWARD(consume(x));\n}\n"
        "void c(int x) {\n  while (x--);\n  JOIN(con, sume)(x);\n}\n"
        "void d(int x) {\n  while (x--);\n  consume(x);\n}\n";
    static const char empty_macro_positive[] =
        "#define BODY(x) ((void)0)\n"
        "#define OBJECT ((void)0)\n"
        "#define ID(x) x\n"
        "void consume(int);\n"
        "void a(int x) { while (x--); BODY(x); }\n"
        "void b(int x) { for (; x; --x); OBJECT; }\n"
        "void c(int x) {\n  while (x--);\n    ID(consume(x));\n}\n"
        "void d(int x) {\n  for (; x; --x);\n    BODY(x);\n}\n";
    static const char empty_macro_heads[] =
        "#define LOOP(x) while (x--)\n"
        "#define ID(x) x\n"
        "#define HEAD(x) ID(while (x--))\n"
        "#define BODY(x) ((void)0)\n"
        "void a(int x) {\n  LOOP(x);\n  BODY(x);\n}\n"
        "void b(int x) {\n  HEAD(x);\n  BODY(x);\n}\n"
        "void c(int x) {\n  LOOP(x);\n    BODY(x);\n}\n"
        "void d(int x) {\n  HEAD(x);\n    BODY(x);\n}\n";
    static const char for_increments[] =
        "int a(int x) { for (; x; x) return 0; }\n"
        "int b(int x) { for (; x; x) break; }\n"
        "int c(int x) { for (; x; x) { x = 0; continue; } }\n"
        "int d(int x) { for (; x; x) { x = 0; } }\n"
        "int e(int x) { for (; x; x) { if (x > 1) return 1; } }\n"
        "int f(int x) { for (; x; x) { if (x) return 1; else return 2; } }\n"
        "int g(int x) { for (; x; x) { while (1) { x = 0; } } }\n"
        "int h(int x) { int a[4]; for (; x; a[5]) return 0; }\n"
        "int i(int x) { int a[4]; for (; x; a[5]) { x = 0; } }\n"
        "int j(int x) { for (; x; x / 0) return 0; }\n"
        "int k(int x) { for (; x; x / 0) { x = 0; } }\n";
    static const char zero_length_array[] =
        "int a(void) { int x[0]; return x[0]; }\n"
        "int b(void) { int x[0]; return x[1]; }\n";
    static const char switch_fixed_shadow[] =
        "enum E : int { A, B, C };\n"
        "int f(enum E e) { switch (e) { case A: return 1; } return 0; }\n"
        "int g(void) { enum E { A, B }; enum E e = A; switch (e) { case A: return 1; case B: return 2; } return 0; }\n"
        "int h(void) { enum E { A, B, C }; enum E e = A; switch (e) { case A: return 1; case B: return 2; } return 0; }\n";
    static const char format_mismatches[] =
        "#include <stdio.h>\n"
        "void a(void){ printf(\"%lld\\n\", 1); }\n"
        "void b(void){ printf(\"%zd\\n\", 1); }\n"
        "void c(void){ printf(\"%n\\n\", (char*)0); }\n"
        "void d(void){ printf(\"%d\\n\", 1, 2); }\n"
        "void e(void){ printf(\"%d\\n\"); }\n"
        "void f(void){ printf(\"%*d\\n\", \"x\", 1); }\n"
        "void g(void){ printf(\"%ls\\n\", (unsigned int*)0); }\n";
    static const char unused_value_statements[] =
        "int f(int x){ (int)x; return 0; }\n"
        "int g(int x){ x ? 1 : 2; return 0; }\n"
        "int h(int x,int y){ (x, y); return 0; }\n"
        "int i(int x){ (void)x; return 0; }\n";
    static const char for_condition[] =
        "int a(int x){ for (; x = 2; ) { x++; } return x; }\n";
    static const char vla_bounds[] =
        "int f(void) { int x; return sizeof(int[x]); }\n"
        "int g(void) { int x; int y[x]; return y[0]; }\n";
    static const char enum_scope[] =
        "enum E { A, B };\n"
        "int f(void) { enum E e = A; { enum E { A, B, C }; } switch (e) { case A: return 1; case B: return 2; } return 0; }\n";
    // Nested enum switches whose cases interleave in the program's case list, case ranges, values outside the enum and
    // a larger unrelated enum: the switches' per-unit case and enumerator-value indexes (#1348).
    static const char switch_nested[] =
        "enum Big { B0, B1, B2, B3, B4, B5, B6, B7, B8, B9, B10, B11 };\n"
        "enum Color { RED, GREEN = 4, BLUE };\n"
        "enum Small { S0 = -1, S1, S2 };\n"
        "int f(enum Color c, enum Small s) {\n"
        "    switch (c) {\n"
        "    case RED:\n"
        "        switch (s) { case S0: return 1; case S2: return 2; }\n"
        "        return 3;\n"
        "    case BLUE:\n"
        "        switch (s) { case S1: return 4; default: return 5; }\n"
        "    case 7: return 6;\n"
        "    }\n"
        "    return 0;\n"
        "}\n"
        "int g(enum Big b, enum Color c) {\n"
        "    switch (b) {\n"
        "    case B11: case B0 ... B3: return 1;\n"
        "    case B5: switch (c) { case GREEN: return 2; case 2: return 9; } return 0;\n"
        "    case B7 ... B9: return 7;\n"
        "    }\n"
        "    return 0;\n"
        "}\n"
        "enum Dup { D3 = 3, D1 = 1, DA = 3, D5 = 5, D2 = 2, DB = 1, D0 = 0, D4 = 4 };\n"
        "int h(enum Dup d) { switch (d) { case D2: return 1; case D5: return 2; } return 0; }\n"
        "int k(enum Dup d) { switch (d) { case DB: return 1; } return 0; }\n";
    static const char switch_many[] =
        "enum E { E0, E1, E2, E3, E4, E5, E6, E7, E8, E9, E10, E11, E12, E13, E14, E15, E16, E17, E18, E19, E20, E21, E22, E23, E24, E25, E26, E27, E28, E29, E30, E31, E32, E33, E34, E35, E36, E37, E38, E39, E40, E41, E42, E43, E44, E45, E46, E47, E48, E49, E50, E51, E52, E53, E54, E55, E56, E57, E58, E59, E60, E61, E62, E63, E64 };\n"
        "int f(enum E e) { switch (e) { case E0: return 0; case E1: return 0; case E2: return 0; case E3: return 0; case E4: return 0; case E5: return 0; case E6: return 0; case E7: return 0; case E8: return 0; case E9: return 0; case E10: return 0; case E11: return 0; case E12: return 0; case E13: return 0; case E14: return 0; case E15: return 0; case E16: return 0; case E17: return 0; case E18: return 0; case E19: return 0; case E20: return 0; case E21: return 0; case E22: return 0; case E23: return 0; case E24: return 0; case E25: return 0; case E26: return 0; case E27: return 0; case E28: return 0; case E29: return 0; case E30: return 0; case E31: return 0; case E32: return 0; case E33: return 0; case E34: return 0; case E35: return 0; case E36: return 0; case E37: return 0; case E38: return 0; case E39: return 0; case E40: return 0; case E41: return 0; case E42: return 0; case E43: return 0; case E44: return 0; case E45: return 0; case E46: return 0; case E47: return 0; case E48: return 0; case E49: return 0; case E50: return 0; case E51: return 0; case E52: return 0; case E53: return 0; case E54: return 0; case E55: return 0; case E56: return 0; case E57: return 0; case E58: return 0; case E59: return 0; case E60: return 0; case E61: return 0; case E62: return 0; case E63: return 0; } return 0; }\n"
        "enum G { G0, G1, G2, G3, G4, G5, G6, G7, G8, G9 };\n"
        "int g(enum G x) { switch (x) { case G0: return 1; case G1: return 1; case G2: return 1; case G3: return 1; case G4: return 1; case G5: return 1; } return 0; }\n";
    // A constant condition no case matches and no default catches (#4744): literals, a const local, enumerators
    // and a cast to an enum (whose completeness clang then leaves), folded and sizeof expressions, a character,
    // ranges, an empty switch, Duff bodies, a _Bool, a case converted into a match and one converted past it,
    // and a nested switch; matching, default, range-hit and non-constant controls stay silent.
    static const char switch_no_case[] =
        "enum E { A = 1, B = 2 };\n"
        "int a(void) { switch (1) { case 2: return 2; } return 0; }\n"
        "int b(void) { switch (1) { case 1: return 1; case 2: return 2; } return 0; }\n"
        "int c(void) { switch (1) { case 2: return 2; default: return 9; } }\n"
        "int d(int x) { switch (x) { case 2: return 2; } return 0; }\n"
        "int e(void) { const int x = 1; switch (x) { case 2: return 2; } return 0; }\n"
        "int f(void) { switch (A) { case B: return 2; } return 0; }\n"
        "int g(void) { switch ((enum E)1) { case B: return 2; } return 0; }\n"
        "int h(void) { switch ((enum E)1) { case 5: return 5; } return 0; }\n"
        "int i(void) { switch ((enum E)1) { case 5 ... 3: return 5; } return 0; }\n"
        "int j(void) { switch (1 + 1) { case 3: return 3; } return 0; }\n"
        "int k(void) { switch ('a') { case 'b': return 2; } return 0; }\n"
        "int l(void) { switch (1) { case 2 ... 5: return 2; } return 0; }\n"
        "int m(void) { switch (3) { case 2 ... 5: return 2; } return 0; }\n"
        "int n(void) { switch (1) { } return 0; }\n"
        "int o(void) { switch (1) { do { case 1: return 1; } while (0); } return 0; }\n"
        "int p(void) { switch (1) { do { case 2: return 2; } while (0); } return 0; }\n"
        "int q(void) { switch ((_Bool)0) { case 1: return 1; } return 0; }\n"
        "int r(void) { switch (1) { case 4294967297LL: return 2; } return 0; }\n"
        "int s(void) { switch (1) { case 4294967298LL: return 2; } return 0; }\n"
        "int t(void) { switch (sizeof(int)) { case 2: return 2; } return 0; }\n"
        "int u(void) { switch (1) { case 1: switch (2) { case 3: return 3; } return 1; } return 0; }\n"
        "int v(int x) { switch (x) { case 1: return 1; } switch (2) { case 3: return 3; } return 0; }\n";
    static const char comma_effects[] =
        "int f(void);\n"
        "int a(void) { int y; (f(), y); return 0; }\n"
        "int c(int x, int y) { (x++, y); return 0; }\n"
        "int d(int x, int y) { x, y; return 0; }\n";
    static const char typedef_void[] =
        "typedef void V;\n"
        "int f(int x) { (V)x; return 0; }\n"
        "int g(int x) { (void)x; return 0; }\n";
    static const char format_positional[] =
        "#include <stdio.h>\n"
        "void a(void) { printf(\"%1$d\\n\", 1); }\n"
        "void b(void) { printf(\"%1$d %2$d\\n\", 1, 2); }\n"
        "void c(void) { printf(\"%b\\n\", 1); }\n"
        "void d(void) { printf(\"%B\\n\", 1); }\n";
    static const char format_exact[] =
        "#include <stdio.h>\n"
        "void a(void) { printf(\"%lld\\n\", 1L); }\n"
        "void b(void) { printf(\"%ld\\n\", 1LL); }\n"
        "void c(void) { printf(\"%llu\\n\", 1UL); }\n"
        "void d(void) { printf(\"%hhn\\n\", (signed char*)0); }\n"
        "void e(void) { printf(\"%hn\\n\", (short*)0); }\n"
        "void f(void) { printf(\"%ln\\n\", (long long*)0); }\n";
    static const char format_precision[] =
        "#include <stdio.h>\n"
        "void a(void) { printf(\"%.*f\\n\", \"x\", 1.0); }\n";
    static const char for_write[] =
        "int f(int x) { for (; x = 2; ) return 1; return 0; }\n";
    static const char brace_initializers[] =
        "enum E { A, B };\n"
        "int a(void) { int x = { 1 }; return x; }\n"
        "int b(void) { char c = { 'a' }; return c; }\n"
        "int c(void) { enum E e = { A }; return e; }\n"
        "int d(void) { int x = { x }; return x; }\n";
    static const char format_n_unsigned[] =
        "#include <stdio.h>\n"
        "#include <stddef.h>\n"
        "void a(void) { printf(\"%n\\n\", (unsigned int*)0); }\n"
        "void b(void) { printf(\"%hhn\\n\", (unsigned char*)0); }\n"
        "void c(void) { printf(\"%hn\\n\", (unsigned short*)0); }\n"
        "void d(void) { printf(\"%ln\\n\", (unsigned long*)0); }\n"
        "void e(void) { printf(\"%lln\\n\", (unsigned long long*)0); }\n"
        "void f(void) { printf(\"%zn\\n\", (size_t*)0); }\n"
        "void g(void) { printf(\"%tn\\n\", (size_t*)0); }\n"
        "void h(void) { printf(\"%jn\\n\", (size_t*)0); }\n"
        "void i(void) { printf(\"%ln\\n\", (long long*)0); }\n"
        "void j(void) { printf(\"%hhn\\n\", (int*)0); }\n";
    static const char comma_unparenthesized[] =
        "int f(void);\n"
        "int a(void) { int x, y; x = 1, y = 2; return x + y; }\n"
        "int b(void) { int x, y = 0; (x = 1, y); return x + y; }\n"
        "int c(void) { int y; (f(), y); return 0; }\n"
        "int d(int x, int y) { x++, y; return 0; }\n"
        "int e(int x, int y) { x, y; return 0; }\n";
    // Long comma chains, whose left operands' starts come from the emission's subtree-start column (#1350): effect-free
    // operands among effectful ones at the chain's start, middle and end, parenthesized and not, and nested chains.
    static const char comma_chains[] =
        "int f(int);\n"
        "int a(int x, int y) { return (x, x += 1, y, x += 2, (y), x += 3, y + 1, x += 4, f(x), y, x += 5, x); }\n"
        "int b(int x, int y) { x += 1, y, x += 2, y, x += 3, (x, y), x += 4, y; return x; }\n"
        "int c(int x) { return (x += 1, (x += 2, x, x += 3), x * 2, (x, (x, x += 4)), x); }\n"
        "int d(int x, int y) { for (x = 0, y; x < 4; x++, y, x++) y += x; return (y, x, y); }\n";
    static const char positional_format_edges[] =
        "#include <stdio.h>\n"
        "void a(void) { printf(\"%2$s\\n\", 1, \"x\"); }\n"
        "void b(void) { printf(\"%2$d\\n\", \"x\", 1); }\n"
        "void c(void) { printf(\"%2$s %1$d\\n\", 1, \"x\"); }\n"
        "void d(void) { printf(\"%2$d\\n\", 1); }\n"
        "void e(void) { printf(\"%1$d\\n\", 1, 2); }\n"
        "void f(void) { printf(\"%3$*1$d\\n\", 2, 0, 7); }\n"
        "void g(void) { printf(\"%1$*2$d\\n\", 7, 2); }\n"
        "void h(void) { printf(\"%1$d %d\\n\", 1, 2); }\n"
        "void i(void) { printf(\"%0$d\\n\", 1); }\n"
        "void j(void) { printf(\"%1$.*2$f\\n\", 1.0, 2); }\n";
    static const char format_integer_class[] =
        "#include <stdio.h>\n"
        "void a(void) { printf(\"%ld\\n\", 1UL); }\n"
        "void b(void) { printf(\"%lld\\n\", 1ULL); }\n"
        "void c(void) { printf(\"%lu\\n\", 1L); }\n"
        "void d(void) { printf(\"%llu\\n\", 1LL); }\n"
        "void e(void) { printf(\"%b\\n\", 1L); }\n"
        "void f(void) { printf(\"%lb\\n\", 1ULL); }\n"
        "void g(void) { printf(\"%hhd\\n\", 1L); }\n"
        "void h(void) { printf(\"%hd\\n\", 1L); }\n"
        "void i(void) { printf(\"%tu\\n\", 1LL); }\n";
    static const char format_promoted_arguments[] =
        "int printf(const char *, ...);\n"
        "void f(_Bool b, short s, unsigned short us, char c, int i, const char *cs, signed char *p, const int *ci) {\n"
        "  printf(\"%c\", b); printf(\"%lc\", b); printf(\"%hhd\", s); printf(\"%hhu\", us);\n"
        "  printf(\"%hhn\", cs); printf(\"%n\", ci);\n"
        "  printf(\"%c\", i); printf(\"%hhd\", c); printf(\"%hhd\", i); printf(\"%hhn\", p);\n"
        "}\n";
    static const char format_specifiers[] =
        "#include <stdio.h>\n"
        "void a(void) { printf(\"%D\\n\", 1); }\n"
        "void b(void) { printf(\"%D\\n\", 1, 2); }\n"
        "void c(void) { printf(\"%D %d\\n\", 1, 2); }\n"
        "void d(void) { printf(\"%!\\n\", 1); }\n"
        "void e(void) { printf(\"%*!\\n\", 1, 2); }\n"
        "void f(void) { printf(\"%.*!\\n\", 1, 2, 3); }\n"
        "void g(void) { printf(\"%*0$d\\n\", 1, 2); }\n"
        "void h(void) { printf(\"%*1$d\\n\", 1, 2); }\n"
        "void i(void) { printf(\"%2$*0$d\\n\", 1, 2); }\n"
        "void j(void) { printf(\"%$\\n\"); }\n"
        "void k(void) { printf(\"%1$!\\n\", 1); }\n"
        "void l(void) { printf(\"%2$!\\n\", 1, 2); }\n"
        "void m(void) { printf(\"%m\\n\"); }\n"
        "void n(void) { printf(\"%D %s\\n\", 1, \"x\"); }\n"
        "void o(void) { printf(\"%Z %s\\n\", 1, \"x\"); }\n"
        "void p(void) { printf(\"%%\\n\", 1); }\n"
        "void q(void) { printf(\"%d %1$d\\n\", 1, 2); }\n";
    static const char format_modifiers[] =
        "#include <stdio.h>\n"
        "void a(void) { printf(\"%qd\\n\", 1); }\n"
        "void b(void) { printf(\"%qd\\n\", 1LL); }\n"
        "void c(void) { printf(\"%qn\\n\", (long long*)0); }\n"
        "void d(void) { printf(\"%qn\\n\", (char*)0); }\n"
        "void e(void) { printf(\"%qs\\n\", (int*)0); }\n"
        "void f(void) { printf(\"%qc\\n\", 1.5); }\n"
        "void g(void) { printf(\"%qp\\n\", 1); }\n"
        "void h(void) { printf(\"%qf\\n\", 1); }\n"
        "void i(void) { printf(\"%wd\\n\", \"x\"); }\n"
        "void j(void) { printf(\"%wc\\n\", 1LL); }\n"
        "void k(void) { printf(\"%ws\\n\", \"x\"); }\n"
        "void l(void) { printf(\"%wp\\n\", 1); }\n"
        "void m(void) { printf(\"%wn\\n\", (int*)0); }\n"
        "void n(void) { printf(\"%w64d\\n\", 1LL); }\n"
        "void o(void) { printf(\"%q64d\\n\", 1LL); }\n"
        "void p(void) { printf(\"%w$d\\n\", 1); }\n"
        "void q(void) { printf(\"%qw$d\\n\", 1); }\n"
        "void r(void) { printf(\"%q!d\\n\", 1); }\n";
    static const char format_argument_order[] =
        "#include <stdio.h>\n"
        "char *s; int x;\n"
        "void a(void) { printf(\"%s %d %d\\n\", 1, s, 3); }\n"
        "void b(void) { printf(\"%s %d %d\\n\", 1, 2); }\n"
        "void c(void) { printf(\"%s %d %d %d\\n\", 1, 2, 3, 4); }\n"
        "void d(void) { printf(\"%*s %d\\n\", s, s, 3); }\n"
        "void e(void) { printf(\"%s %*d\\n\", 1, x, s); }\n"
        "void f(void) { printf(\"%n %d\\n\", s, x); }\n";
    static const char comma_statements[] =
        "int y;\n"
        "struct S { int m; };\n"
        "void a(void) { int a; (a, y); }\n"
        "void b(void) { int b; (b + 1, y); }\n"
        "void c(void) { int c; ((int)c, y); }\n"
        "void d(void) { int d; ((long)d, y); }\n"
        "void e(void) { int e; (e = 1, y); y = e; }\n"
        "void f(int x) { (x == 1, y); }\n"
        "void g(int x) { (x != 1, y); }\n"
        "void h(void) { int h; ((void)h, y); }\n"
        "void i(void) { int *p; ((void*)p, y); }\n"
        "void j(void) { int j; (j ? j : 1, y); }\n"
        "void k(void) { int k; ((k), (k), y); }\n"
        "void l(void) { int l; (l + 0, y); }\n"
        "void m(void) { int m; m, y; }\n"
        "void n(void) { struct S s; (s.m, y); }\n"
        "void o(void) { for (int i = 0, j = 0; i < 3; i++) y += j; }\n"
        "void p(void) { int v = (v, 1); (void)v; }\n"
        "void q(void) { int q; q; (q, y); }\n"
        "void r(void) { long r; ((void*)r, y); }\n"
        "void s(void) { long s; ((const void*)s, y); }\n"
        "void t(void) { int t; (t, (void*)&t); }\n"
        "void u(void) { long u; (void*)u; y += u; }\n";
    static const char self_init_edges[] =
        "int a(void) { int x = x; return x; }\n"
        "int b(void) { int x = { x }; return x; }\n"
        "int c(void) { int x = { x + 1 }; return x; }\n"
        "int d(void) { int x = { (x = 2, x) }; return x; }\n"
        "int e(void) { int x; x = x; x; return 0; }\n"
        "int f(void) { int x; x = x; return x; }\n"
        "int g(void) { int x = { (x, 1) }; return x; }\n"
        "int h(void) { int x = { (int)x }; return x; }\n"
        "int i(void) { int x = { x = x }; return x; }\n"
        "int j(void) { int x = { x++ }; return x; }\n"
        "int k(void) { int x = { 0 ? x : 1 }; return x; }\n"
        "int l(void) { int x = { 1 ? 1 : x }; return x; }\n"
        "int m(void) { int x = { sizeof(x) ? 0 : x }; return x; }\n"
        "int n(void) { int x = { !x }; return x; }\n"
        "int o(void) { int x = { x || 1 }; return x; }\n"
        "int p(void) { int x = { x && 1 }; return x; }\n"
        "int q(void) { int x = (x = x); return x; }\n"
        "int r(void) { int x; x = (x); x; return 0; }\n";
    // #1349: the brace scan's candidates, at and across its 64-token blocks: sizeof and __alignof__ operands, members
    // after `.` and `->` (one straddling a block edge), statement expressions, and a later declarator's initializer.
    static const char self_init_scan[] =
        "struct P { int x; int y; };\n"
        "int a(void) { int x = { sizeof(x) + x }; return x; }\n"
        "int b(void) { int x = { (int)sizeof x }; return x; }\n"
        "int c(void) { struct P p = { 1, 2 }; int x = { p.x }; return x; }\n"
        "int d(struct P *q) { int x = { q->x }; return x; }\n"
        "int e(void) { int x = { ({ int y = { x }; y; }) }; return x; }\n"
        "int f(void) { int x = { __alignof__(x) + x }; return x; }\n"
        "int g(void) { int x = { sizeof(int[sizeof(x)]) + 0 }; return x; }\n"
        "int i(void) { int x = { 0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+x }; return x; }\n"
        "int j(void) { int x = { 0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+x }; return x; }\n"
        "int k(void) { int x = { (0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+x) }; return x; }\n"
        "int l(void) { struct P p = { 1, 2 }; int x = { (0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+p.x) }; return x; }\n"
        "int m(void) { struct P p = { 1, 2 }; int x = { (0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+p.x+x) }; return x; }\n"
        "int n(void) { int x = { 0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+x+x }; return x; }\n"
        "int o(void) { int x = { sizeof(0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+x) + x }; return x; }\n"
        "int p(void) { struct P x = { .x = 1, .y = x.x }; return x.y; }\n"
        "int q(void) { int *x = { &x[0] }; return x != 0; }\n"
        "int r(void) { int x = { 0 }, y = { x }; return x + y; }\n"
        "int s(void) { int y = { y + sizeof(y) }; return y; }\n";
    static const char format_shadowed[] =
        "void f(void (*printf)(const char *, ...)) { printf(\"%d\", \"x\"); }\n"
        "int printf(const char *, ...);\n"
        "void g(void) { printf(\"%d\", \"x\"); }\n";
    static const char format_scanf_archetype[] =
        "__attribute__((format(scanf, 1, 2))) int myscanf(const char *, ...);\n"
        "void f(void) { myscanf(\"%d %s\", (int*)0, (char*)0); }\n";
    static const char format_varargs_index[] =
        "#include <stdarg.h>\n"
        "__attribute__((format(printf, 1, 0))) void render(const char *, va_list);\n"
        "void f(va_list ap) { render(\"%d %s\", ap); render(\"%Q\", ap); }\n";
    static const char self_assign_members[] =
        "void f(void) { int x = 0; x = x; union U { int a; int b; } u; u.a = u.b; u.a = u.a; }\n";
    static const char format_nonliteral_call[] =
        "const char *get_format(void);\n"
        "int printf(const char *, ...);\n"
        "void f(char *s) { printf(get_format()); printf(s); }\n";
    static const char enum_unary_selectors[] =
        "enum E { EA, EB };\n"
        "int f(enum E e) { switch (e) { case EA: return 0; } return 0; }\n"
        "int g(enum E e) { switch (-e) { case 0: return 0; } return 0; }\n"
        "int h(enum E e) { switch (~e) { case 0: return 0; } return 0; }\n";
    // A selector whose first token is not its root's (#3200): the switch reads the operand of its condition's promotion,
    // not the node of the selector's first token; the warning stays at that token. A conditional, a promotion and a cast
    // to an integer are no enumeration's values, as in clang.
    static const char enum_selector_roots[] =
        "enum E { A, B, C };\n"
        "struct S { enum E kind; enum E bits : 2; int n; };\n"
        "enum E table[4];\n"
        "enum E get(void);\n"
        "enum E (*getter)(void);\n"
        "typedef enum E TE;\n"
        "int f(struct S* s) { switch (s->kind) { case A: return 1; case B: return 2; } return 0; }\n"
        "int g(enum E e) { switch (e) { case A: return 1; case B: return 2; } return 0; }\n"
        "int h(enum E e) { switch ((e)) { case A: return 1; case B: return 2; } return 0; }\n"
        "int i(enum E* e) { switch (*e) { case A: return 1; case B: return 2; } return 0; }\n"
        "int j(enum E* e) { switch (e[0]) { case A: return 1; case B: return 2; } return 0; }\n"
        "int k(void) { switch (get()) { case A: return 1; case B: return 2; } return 0; }\n"
        "int l(enum E e, int c) { switch (c ? e : e) { case A: return 1; case B: return 2; } return 0; }\n"
        "int m1(struct S s) { switch (s.kind) { case A: return 1; case B: return 2; } return 0; }\n"
        "int m2(struct S* s) { switch (s->bits) { case A: return 1; case B: return 2; } return 0; }\n"
        "int m3(enum E e) { switch (e = A) { case A: return 1; case B: return 2; } return 0; }\n"
        "int m4(enum E e) { switch (e++) { case A: return 1; case B: return 2; } return 0; }\n"
        "int m5(int x) { switch ((enum E)x) { case A: return 1; case B: return 2; } return 0; }\n"
        "int m6(enum E e) { switch ((0, e)) { case A: return 1; case B: return 2; } return 0; }\n"
        "int m7(enum E e) { switch (({ e; })) { case A: return 1; case B: return 2; } return 0; }\n"
        "int m8(enum E e) { switch (*&e) { case A: return 1; case B: return 2; } return 0; }\n"
        "int m9(int i) { switch (table[i]) { case A: return 1; case B: return 2; } return 0; }\n"
        "int m10(void) { switch (getter()) { case A: return 1; case B: return 2; } return 0; }\n"
        "int m11(enum E e) { switch (+e) { case A: return 1; case B: return 2; } return 0; }\n"
        "int m12(enum E e) { switch ((int)e) { case A: return 1; case B: return 2; } return 0; }\n"
        "int m13(enum E e) { switch (((e))) { case A: return 1; case B: return 2; } return 0; }\n"
        "int m14(struct S* s) { switch (s->kind) { case A: return 1; case B: return 2; case C: return 3; } return 0; }\n"
        "int m15(struct S* s) { switch (s->kind) { case A: return 1; case B: return 2; default: return 3; } }\n"
        "int m16(int c, enum E e) { switch (c ? e : A) { case A: return 1; case B: return 2; } return 0; }\n"
        "int m17(enum E e) { switch (_Generic(e, default: e)) { case A: return 1; case B: return 2; } return 0; }\n"
        "int m18(enum E e) { switch (e += 1) { case A: return 1; case B: return 2; } return 0; }\n"
        "int m19(enum E e) { switch (--e) { case A: return 1; case B: return 2; } return 0; }\n"
        "int m20(struct S* s) { switch ((s)->kind) { case A: return 1; case B: return 2; } return 0; }\n"
        "int m21(enum E e) { switch (__extension__ e) { case A: return 1; case B: return 2; } return 0; }\n"
        "int m22(TE* t) { switch (t[1]) { case A: return 1; case B: return 2; } return 0; }\n"
        "int m23(volatile struct S* s) { switch (s->kind) { case A: return 1; case B: return 2; } return 0; }\n"
        "int m24(struct S* s) { switch (s->n) { case A: return 1; case B: return 2; } return 0; }\n"
        "int m25(struct S* s) { switch (s->kind) { case A: case B: case C: return 1; case 7: return 2; } return 0; }\n"
        "int m26(struct S* s) { switch (s[0].kind) { case A ... C: return 1; case 5 ... 3: return 2; } return 0; }\n"
        "int m27(enum E* p) { switch ((p[0])) { } return 0; }\n";
    static const char format_wide_pointer[] =
        "int printf(const char *, ...);\n"
        "void f(void) { printf(\"%ls\", 1); printf(\"%ls\", (int*)0); }\n";
    static const char boundary_return_uninit[] =
        "int f(int c) { int x; if (c) return 1; x; }\n"
        "int g(int c) { int y = 1; if (c) return y; }\n";
    // `__printf__` is the printf archetype after the attribute checker's underscore stripping, with a
    // well-typed control beside the mismatch.
    static const char format_reserved_archetype[] =
        "__attribute__((format(__printf__, 1, 2))) void report(const char *, ...);\n"
        "__attribute__((format(__gnu_printf__, 1, 2))) void report_gnu(const char *, ...);\n"
        "void f(void) { report(\"%d\", \"x\"); report_gnu(\"%s\", 1); report(\"%d %s\", 1, \"x\"); }\n";
    // A va_list format keeps scanning past an invalid conversion; a positioned one stops once its index
    // passes the call's own argument count, as clang's data arguments start at the call's first there.
    static const char format_varargs_invalid[] =
        "#include <stdarg.h>\n"
        "__attribute__((format(printf, 1, 0))) void render(const char *, va_list);\n"
        "__attribute__((format(printf, 3, 0))) void render3(int, int, const char *, va_list, int);\n"
        "void f(va_list ap) {\n"
        "    render(\"%Q %Q\", ap);\n"
        "    render(\"%Q%\", ap);\n"
        "    render(\"%2$Q %Q\", ap);\n"
        "    render(\"%3$Q %Q\", ap);\n"
        "    render3(1, 1, \"%5$Q %Q\", ap, 1);\n"
        "    render3(1, 1, \"%6$Q %Q\", ap, 1);\n"
        "}\n";
    // Conditional formats: a constant condition selects one arm after its casts convert it, both arms check
    // in true-first order otherwise, and a nest deeper than the leaf worklist's first capacity grows it.
    static const char format_conditional[] =
        "int printf(const char *, ...);\n"
        "void f(int c, int c0) {\n"
        "    printf((unsigned char)256 ? \"%d\" : \"%s\", \"x\");\n"
        "    printf((unsigned char)257 ? \"%s\" : \"%d\", \"x\");\n"
        "    printf((_Bool)256 ? \"%s\" : \"%d\", \"x\");\n"
        "    printf((char)512 ? \"%d\" : \"%s\", \"x\");\n"
        "    printf(c ? \"%d\" : \"%s\", \"x\");\n"
        "    printf(c ? \"%d %d\" : \"%s\", 1);\n"
        "    printf(c ? (c0 ? \"%s\" : \"%d\") : (const char *)\"%p\", 1);\n"
        "    printf(1 ? \"%d\" : (c ? \"%s\" : \"%p\"), \"x\");\n"
        "    printf("
        "(c ? (c ? (c ? (c ? (c ? (c ? (c ? (c ? (c ? (c ? "
        "(c ? (c ? (c ? (c ? (c ? (c ? (c ? (c ? (c ? (c ? "
        "(c ? (c ? (c ? (c ? (c ? (c ? (c ? (c ? (c ? (c ? "
        "(c ? (c ? (c ? (c ? (c ? (c ? (c ? (c ? (c ? (c ? "
        "\"%d\""
        " : \"%s\") : \"%s\") : \"%s\") : \"%s\") : \"%s\") : \"%s\") : \"%s\") : \"%s\") : \"%s\") : \"%s\")"
        " : \"%s\") : \"%s\") : \"%s\") : \"%s\") : \"%s\") : \"%s\") : \"%s\") : \"%s\") : \"%s\") : \"%s\")"
        " : \"%s\") : \"%s\") : \"%s\") : \"%s\") : \"%s\") : \"%s\") : \"%s\") : \"%s\") : \"%s\") : \"%s\")"
        " : \"%s\") : \"%s\") : \"%s\") : \"%s\") : \"%s\") : \"%s\") : \"%s\") : \"%s\") : \"%s\") : \"%s\")"
        ", 1.0);\n"
        "}\n";
    static const struct
    {
        const char* source;
        const char* options[5];
    } cases[] = {
        { defaults, { NULL, NULL, NULL, NULL } },
        { wall, { "-Wall", NULL, NULL, NULL } },
        { extra, { "-Wextra", NULL, NULL, NULL } },
        { promoted, { "-Werror", NULL, NULL, NULL } },
        { unused_function, { "-Werror=unused-function", NULL, NULL, NULL } },
        { unused_const, { "-Wall", NULL, NULL, NULL } },
        { uninit_contexts, { "-Wall", NULL, NULL, NULL } },
        { format_wide, { "-Wall", NULL, NULL, NULL } },
        { switch_alias, { "-Wall", NULL, NULL, NULL } },
        { sign_zero, { "-Wextra", NULL, NULL, NULL } },
        { array_shapes, { "-Wall", NULL, NULL, NULL } },
        { unused_chains, { "-Wall", NULL, NULL, NULL } },
        { unused_values, { "-Wall", NULL, NULL, NULL } },
        { statement_expressions, { "-Wall", NULL, NULL, NULL } },
        // Isolate the returned-address diagnostic from the pointer-bool warning in `&x ? p : p`.
        { return_stack, { "-Wall", "-Wno-pointer-bool-conversion", NULL, NULL } },
        { generic_selection, { "-Wall", NULL, NULL, NULL } },
        { kr_deprecated, { NULL, NULL, NULL, NULL } },
        { self_initialization, { "-Wall", NULL, NULL, NULL } },
        { unused_but_set_parameters, { "-Wextra", NULL, NULL, NULL } },
        { empty_else_body, { "-Wall", NULL, NULL, NULL } },
        { empty_recovery, { "-Wempty-body", NULL, NULL, NULL } },
        { empty_bodies, { "-Wall", NULL, NULL, NULL } },
        {
            empty_macro_bodies,
            {
                "-Wall",
                "-Werror=empty-body",
                NULL,
                NULL,
            },
        },
        {
            empty_macro_arguments,
            {
                "-Wall",
                "-Werror=empty-body",
                NULL,
                NULL,
            },
        },
        {
            empty_macro_positive,
            {
                "-Wall",
                NULL,
                NULL,
                NULL,
            },
        },
        {
            empty_macro_positive,
            {
                "-Wall",
                "-Wno-empty-body",
                NULL,
                NULL,
            },
        },
        {
            empty_macro_heads,
            {
                "-Wall",
                NULL,
                NULL,
                NULL,
            },
        },
        { for_increments, { "-Wall", "-Wextra", NULL, NULL } },
        { zero_length_array, { "-Wall", NULL, NULL, NULL } },
        { switch_fixed_shadow, { "-Wall", NULL, NULL, NULL } },
        { format_mismatches, { "-Wall", NULL, NULL, NULL } },
        { unused_value_statements, { "-Wall", NULL, NULL, NULL } },
        { for_condition, { "-Wall", NULL, NULL, NULL } },
        { vla_bounds, { "-Wall", NULL, NULL, NULL } },
        { enum_scope, { "-Wall", NULL, NULL, NULL } },
        { switch_many, { "-Wall", NULL, NULL, NULL } },
        { switch_nested, { "-Wall", NULL, NULL, NULL } },
        { switch_no_case, { NULL, NULL, NULL, NULL } },
        { comma_effects, { "-Wall", "-Wextra", NULL, NULL } },
        { typedef_void, { "-Wall", NULL, NULL, NULL } },
        { format_positional, { "-Wall", NULL, NULL, NULL } },
        { format_exact, { "-Wall", NULL, NULL, NULL } },
        { format_precision, { "-Wall", NULL, NULL, NULL } },
        { for_write, { "-Wall", "-Wextra", NULL, NULL } },
        { brace_initializers, { "-Wall", NULL, NULL, NULL } },
        { format_n_unsigned, { "-Wall", NULL, NULL, NULL } },
        { comma_unparenthesized, { "-Wall", "-Wextra", NULL, NULL } },
        { comma_chains, { "-Wall", "-Wextra", NULL, NULL } },
        { positional_format_edges, { "-Wall", NULL, NULL, NULL } },
        { format_integer_class, { "-Wall", NULL, NULL, NULL } },
        { format_promoted_arguments, { NULL, NULL, NULL, NULL } },
        { format_specifiers, { "-Wall", NULL, NULL, NULL } },
        { format_modifiers, { "-Wall", NULL, NULL, NULL } },
        { format_argument_order, { "-Wall", NULL, NULL, NULL } },
        { comma_statements, { "-Wall", "-Wextra", NULL, NULL } },
        { self_init_edges, { "-Wall", NULL, NULL, NULL } },
        { self_init_scan, { "-Wall", NULL, NULL, NULL } },
        { wall, { "-Wall", "-Wno-unused-variable", "-Wno-switch", "-Wno-dangling-else", NULL } },
        { clean, { "-Wall", "-Wextra", "-Werror", NULL } },
        { format_shadowed, { "-Wall", NULL, NULL, NULL } },
        { format_scanf_archetype, { "-Wall", NULL, NULL, NULL } },
        { format_varargs_index, { "-Wall", NULL, NULL, NULL } },
        { self_assign_members, { "-Wall", "-Wextra", NULL, NULL } },
        { format_nonliteral_call, { "-Wall", NULL, NULL, NULL } },
        { enum_unary_selectors, { "-Wall", NULL, NULL, NULL } },
        { enum_selector_roots, { "-Wall", NULL, NULL, NULL } },
        { format_wide_pointer, { "-Wall", NULL, NULL, NULL } },
        { boundary_return_uninit, { "-Wall", "-Wextra", NULL, NULL } },
        { format_reserved_archetype, { "-Wall", "-Werror", NULL, NULL } },
        { format_varargs_invalid, { "-Wall", NULL, NULL, NULL } },
        { format_conditional, { "-Wall", NULL, NULL, NULL } },
    };
    char source_path[512];
    snprintf(source_path, sizeof(source_path), "%s/common-warnings.c", directory);
    for (uint32_t c = 0; c < BUSTER_ARRAY_LENGTH(cases); c += 1)
    {
        const bool written = parse_test_write(source_path, cases[c].source, strlen(cases[c].source));
        check_test_expect(test, written, "common warning fixture is written");
        for (uint32_t mode = 0; written && mode < 2; mode += 1)
        {
            char* oracle_arguments[12] = { (char*)clang, "-std=gnu17", "-fsyntax-only", "-fno-caret-diagnostics", "-fno-color-diagnostics", source_path };
            char* checker_arguments[12] = { (char*)executable, "-std=gnu17", "-fsyntax-only", source_path };
            uint32_t oracle_count = 6;
            uint32_t checker_count = 4;
            for (uint32_t o = 0; o < BUSTER_ARRAY_LENGTH(cases[c].options); o += 1)
            {
                if (cases[c].options[o] != NULL)
                {
                    oracle_arguments[oracle_count++] = (char*)cases[c].options[o];
                    checker_arguments[checker_count++] = (char*)cases[c].options[o];
                }
            }
            oracle_arguments[oracle_count] = NULL;
            if (mode == 0)
            {
                checker_arguments[checker_count++] = (char*)"--scalar";
            }
            checker_arguments[checker_count] = NULL;
            char* expected = NULL;
            char* actual = NULL;
            const int oracle = check_test_driver_spawn(oracle_arguments, &expected);
            const int result = check_test_driver_spawn(checker_arguments, &actual);
            char filtered_expected[16384];
            char filtered_actual[16384];
            const bool fit = check_test_driver_common_output(expected != NULL ? expected : "", filtered_expected, sizeof(filtered_expected)) &&
                             check_test_driver_common_output(actual != NULL ? actual : "", filtered_actual, sizeof(filtered_actual));
            char fit_description[160];
            snprintf(fit_description, sizeof(fit_description), "common warning case %u %s diagnostics fit the comparison buffer", c, mode == 0 ? "scalar" : "vector");
            check_test_expect(test, fit, fit_description);
            const char* path = mode == 0 ? "scalar" : "vector";
            char description[160];
            snprintf(description, sizeof(description), "common warning case %u %s diagnostics agree with Clang", c, path);
            const bool same = fit && oracle >= 0 && result == oracle && strcmp(filtered_expected, filtered_actual) == 0;
            check_test_expect(test, same, description);
            if (!same)
            {
                fprintf(stderr, "common warning case %u %s:\nClang:\n%s\nCheck:\n%s\n", c, path, filtered_expected, filtered_actual);
            }
            free(actual);
            free(expected);
        }
    }
    unlink(source_path);
    // Clang leaves a header's file-scope variables unused: every unit that includes the header shares them, so their
    // warnings belong to no one unit. The compiler's own main.c includes such files, and -Wall -Werror must accept it.
    static const char header[] = "static int header_variable;\nstatic const int header_const = 2;\n";
    static const char header_source[] = "#include \"common-warnings-header.h\"\nint main(void) { return 0; }\n";
    char header_path[512];
    snprintf(header_path, sizeof(header_path), "%s/common-warnings-header.h", directory);
    const bool written = parse_test_write(header_path, header, strlen(header)) &&
                         parse_test_write(source_path, header_source, strlen(header_source));
    check_test_expect(test, written, "common warning header fixture is written");
    for (uint32_t mode = 0; written && mode < 2; mode += 1)
    {
        char* oracle_arguments[10] = { (char*)clang, "-std=gnu17", "-fsyntax-only", "-fno-caret-diagnostics", "-fno-color-diagnostics",
                                       "-Wall", "-Wextra", "-Werror", source_path, NULL };
        char* checker_arguments[10] = { (char*)executable, "-std=gnu17", "-fsyntax-only", "-Wall", "-Wextra", "-Werror", source_path,
                                        mode == 0 ? (char*)"--scalar" : NULL, NULL };
        char* expected = NULL;
        char* actual = NULL;
        const int oracle = check_test_driver_spawn(oracle_arguments, &expected);
        const int result = check_test_driver_spawn(checker_arguments, &actual);
        char filtered_expected[1024];
        char filtered_actual[1024];
        const bool fit = check_test_driver_common_output(expected != NULL ? expected : "", filtered_expected, sizeof(filtered_expected)) &&
                         check_test_driver_common_output(actual != NULL ? actual : "", filtered_actual, sizeof(filtered_actual));
        const bool same = fit && oracle >= 0 && result == oracle && strcmp(filtered_expected, filtered_actual) == 0;
        check_test_expect(test, same, mode == 0 ? "header file-scope variables stay unused in the scalar path"
                                                : "header file-scope variables stay unused in the vector path");
        free(actual);
        free(expected);
    }
    unlink(header_path);
    unlink(source_path);
    check_test_driver_common_exhaustion(test, executable, directory);
}
