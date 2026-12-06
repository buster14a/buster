// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// #4109's static-address regressions, owned by c_tape_test.c. Sources and case metadata are runtime data: changing
// an input rebuilds nothing. A warning must leave without an object, at each window/thread arrangement, for its kind's
// reason (`bounds`, `packed` for a packed member's address made another pointer, `member` for a packed member's
// address as an operand, or a record's, an array's or a pointer's); -w must take the same source. The accepted
// programs run against their frozen Clang results.

#include <inttypes.h>

static bool tape_test_static_addresses(const TapeTestPaths* paths)
{
    FILE* const cases = fopen("tests/tape/static-address/cases.txt", "r");
    bool ok = cases != NULL;
    uint32_t accepted = 0;
    uint32_t refused = 0;
    char seen[64][128];
    uint32_t count = 0;
    while (ok)
    {
        char kind[16];
        char file[128];
        int64_t argument = 0;
        int64_t expected = 0;
        const int fields = fscanf(cases, "%15s %" SCNd64 " %" SCNd64 " %127s", kind, &argument, &expected, file);
        if (fields == EOF)
        {
            ok = !ferror(cases);
            break;
        }
        const bool valid = fields == 4 && count < 64u && strchr(file, '/') == NULL && strstr(file, "..") == NULL;
        if (!valid)
        {
            ok = false;
        }
        else
        {
            for (uint32_t i = 0; i < count; i += 1)
            {
                ok = ok && strcmp(file, seen[i]) != 0;
            }
            memcpy(seen[count++], file, strlen(file) + 1u);
            char path[256];
            const int length = snprintf(path, sizeof(path), "tests/tape/static-address/%s", file);
            uint64_t size = 0;
            uint8_t* const source = ok && length > 0 && (size_t)length < sizeof(path) ? tape_test_read(path, &size) : NULL;
            ok = source != NULL && tape_test_write(paths->source, (const char*)source, size);
            free(source);
            const bool run = strcmp(kind, "accept") == 0;
            const char* const reason = strcmp(kind, "bounds") == 0 ? "-Warray-bounds" : strcmp(kind, "packed") == 0 ? "aren't compatible" : strcmp(kind, "member") == 0 ? "-Waddress-of-packed-member" : NULL;
            if (ok && run)
            {
                tape_test_quiet = false;
                uint8_t* const object = tape_test_objects(paths, file, &size);
                ok = object != NULL && tape_test_call(object, size, file, argument, expected);
                free(object);
                accepted += ok;
            }
            else if (ok && reason != NULL)
            {
                char first[512] = { 0 };
                for (uint32_t way = 0; way < 4u && ok; way += 1)
                {
                    tape_test_pipe = (way & 1u) != 0;
                    tape_test_quiet = false;
                    const uint32_t tokens = way >> 1;
                    const char* bail = NULL;
                    const int status = tape_test_compile(paths, tokens, tokens, &bail);
                    const bool left = status == 1 && bail != NULL && strstr(bail, reason) != NULL && access(paths->object, F_OK) != 0;
                    if (left && way == 0)
                    {
                        snprintf(first, sizeof(first), "%s", bail);
                    }
                    const bool same = left && strcmp(first, bail) == 0;
                    tape_test_quiet = true;
                    const char* quiet_bail = NULL;
                    const int quiet_status = same ? tape_test_compile(paths, tokens, tokens, &quiet_bail) : -1;
                    ok = same && quiet_status == 0 && access(paths->object, F_OK) == 0;
                    if (!ok)
                    {
                        fprintf(stderr, "test-tape: static address %s, way %u: status %d (%s), quiet status %d (%s)\n", file, way, status,
                                bail != NULL ? bail : "no reason", quiet_status, quiet_bail != NULL ? quiet_bail : "no reason");
                    }
                    (void)unlink(paths->object);
                }
                refused += ok;
            }
            else
            {
                ok = false;
            }
            tape_test_pipe = false;
            tape_test_quiet = true;
        }
    }
    if (cases != NULL)
    {
        ok = fclose(cases) == 0 && ok;
    }
    ok = ok && accepted != 0 && refused != 0;
    if (!ok)
    {
        fprintf(stderr, "test-tape: static-address runtime cases failed\n");
    }
    return ok;
}
