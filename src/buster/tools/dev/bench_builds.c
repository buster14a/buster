// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// wf_bench --check-builds, part of tools/dev/bench.c: whether the comparisons on the 9700X can build an old and a new
// revision (docs/commands/wavefront-timing.md). It times nothing.
//
//   wf_bench --check-builds DIR [REV]     REV (HEAD) beside each revision of builds_old
//
// --sweep and --linker compile both sides of a change from the sides' own descriptions, so a change to how the programs are
// built, or to where their sources are, can leave them unable to build one of the two. Each pair is built as they do it,
// buster-cc and buster-opt at two pads and buster-ld at its four places. Each driver has to show that it is the one, and the places have to
// differ.

// The last revisions before the steps of #6269 that change how a revision is built (docs/structure.md, the steps): Mod 2, 5 and
// 8 add theirs. The first stands for them until then.
static const char* const builds_old[] = {
    "98cfd653dfea903db623864a47b4ad60fb9db7f5", // before Mod 1
};

#define BUSTER_BUILDS_PADS 2u
#define BUSTER_BUILDS_COMMANDS (4u * BUSTER_BUILDS_PADS + 2u)

static int builds_check(const char* directory, const char* revision)
{
    const char* head = wfb_corpora_ask(wfb_text("git rev-parse --verify --quiet '%s^{commit}'", wfs_plain(revision)));
    if (head[0] == '\0')
    {
        wfb_corpora_die("no revision %s", revision);
    }
    wfs_plain(directory);
    wfs_expect(wfs_shell("[ ! -e '%s' ] || [ -e '%s/builds' ] || [ -z \"$(ls -A '%s')\" ]", directory, directory, directory), "finding only an earlier check in the directory");
    for (size_t i = 0u; i < sizeof(builds_old) / sizeof(builds_old[0]); i += 1u)
    {
        wfs_expect(wfs_shell("rm -rf '%s' && mkdir -p '%s' && : > '%s/builds'", directory, directory, directory), "making the directory");
        wfs_tree(directory, wfs_sides[0], builds_old[i]);
        wfs_tree(directory, wfs_sides[1], head);
        // Each side's, buster-cc's first and then buster-opt's.
        const WfsFlags flags[2][2] = {
            { wfs_flags(directory, wfs_sides[0], WFS_DRIVER_CC), wfs_flags(directory, wfs_sides[0], WFS_DRIVER_OPT) },
            { wfs_flags(directory, wfs_sides[1], WFS_DRIVER_CC), wfs_flags(directory, wfs_sides[1], WFS_DRIVER_OPT) },
        };
        char* commands[BUSTER_BUILDS_COMMANDS];
        // The longest first.
        for (uint32_t job = 0u; job < 4u * BUSTER_BUILDS_PADS; job += 1u)
        {
            const bool optimizing = job < 2u * BUSTER_BUILDS_PADS;
            commands[job] = wfs_driver(directory, wfs_sides[job % 2u], optimizing ? WFS_DRIVER_OPT : WFS_DRIVER_CC, &flags[job % 2u][optimizing ? 1u : 0u], wfs_pads[job / 2u % BUSTER_BUILDS_PADS],
                                       optimizing ? "buster-opt" : "buster-cc");
        }
        commands[4u * BUSTER_BUILDS_PADS] = linker_builder(directory, wfs_sides[0]);
        commands[4u * BUSTER_BUILDS_PADS + 1u] = linker_builder(directory, wfs_sides[1]);
        wfs_expect(wfs_commands(commands, BUSTER_BUILDS_COMMANDS) ? 0 : 1, "building both sides");
        if (__builtin_cpu_supports("avx512vbmi2"))
        {
            wfs_expect(wfs_shows_mode(directory, WFS_DRIVER_CC, "buster-cc") && wfs_shows_mode(directory, WFS_DRIVER_OPT, "buster-opt") ? 0 : 1, "asking the drivers what they are");
        }
        for (uint32_t side = 0u; side < 2u; side += 1u)
        {
            linker_build_places(directory, wfs_sides[side], "0", false);
            wfs_side_places(directory, wfs_sides[side], (WfsPlaces){ .program = "buster-cc", .names = wfs_pads, .count = BUSTER_BUILDS_PADS, .set = &wfb_hot_driver });
            wfs_side_places(directory, wfs_sides[side], (WfsPlaces){ .program = "buster-opt", .names = wfs_pads, .count = BUSTER_BUILDS_PADS, .set = &wfb_hot_optimizer });
            wfs_side_places(directory, wfs_sides[side], linker_places);
        }
    }
    printf("wf_bench --check-builds: --sweep and --linker can build %.9s beside %zu old revision%s\n", head, sizeof(builds_old) / sizeof(builds_old[0]),
           sizeof(builds_old) / sizeof(builds_old[0]) == 1u ? "" : "s");
    return 0;
}
