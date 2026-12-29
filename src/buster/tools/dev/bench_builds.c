// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// wf_bench --check-builds, part of tools/dev/bench.c: whether the comparisons on the 9700X can build an old and a new
// revision (docs/commands/wavefront-timing.md). It times nothing.
//
//   wf_bench --check-builds DIR [REV]     REV (HEAD) beside each revision of builds_old
//
// --sweep and --linker compile both sides of a change from the sides' own descriptions, so a change to how the programs are
// built, or to where their sources are, can leave them unable to build one of the two. Each pair is built as they do it,
// buster-cc and buster-opt at two pads and buster-ld at its four places, and the places have to differ. For a revision
// with cc.ld, also check buster-cc's full sweep and the effect of cold growth at each pad (#6775).

// The last revisions before the steps of #6269 that change how a revision is built (docs/structure.md, the steps): Mod 2, 5 and
// 8 add theirs. The first stands for them until then.
static const char* const builds_old[] = {
    "98cfd653dfea903db623864a47b4ad60fb9db7f5", // before Mod 1
};

#define BUSTER_BUILDS_PADS 2u
#define BUSTER_BUILDS_COMMANDS (3u * BUSTER_BUILDS_PADS + BUSTER_WFS_PADS + 2u)

// Extend the real input sections without recompiling. A whole page of never-run code can move a function without
// changing its page offset, so compare full addresses. Include the entry in ordinary .text alongside the sweep's seven.
static void builds_cold_text(const char* directory, const WfsFlags* flags)
{
    static const WfbHotSet functions = { { BUSTER_WF_HOT_ENGINE, "wf_cc_start" }, BUSTER_WFB_HOT_SYM_COUNT, "" };
    static const struct
    {
        const char* section;
        uint32_t bytes;
    } growth[] = {
        { ".text.unlikely.", 4080u },
        { ".text.unlikely.", 4160u },
        { ".text.wf_cold_tail", 4160u },
        { ".text.wf_cold", 4160u },
        { ".text.wf_cold_end", 4160u },
    };
    wfs_side_places(directory, "head", (WfsPlaces){ .program = "buster-cc", .names = wfs_pads, .count = BUSTER_WFS_PADS, .set = &functions, .line_places = 4u });
    for (uint32_t p = 0u; p < BUSTER_WFS_PADS; p += 1u)
    {
        const char* pad = wfs_pads[p];
        const char* place = wfb_text("%s/head/p%s", directory, pad);
        uint64_t before[BUSTER_WFB_HOT_SYM_COUNT];
        char error[256];
        if (!wfb_read_elf_hot_addrs(wfb_text("%s/buster-cc", place), &functions, before, error, sizeof(error)))
        {
            wfb_corpora_die("%s: %s", place, error);
        }
        for (size_t i = 0u; i < sizeof(growth) / sizeof(growth[0]); i += 1u)
        {
            wfs_expect(wfs_shell("cd '%s/src-head' && PATH=\"$(cat ../head.path):$PATH\" && o=../head/p%s && "
                                 "llvm-objcopy -O binary --only-section=%s $o/buster-cc.o $o/section && test -s $o/section && "
                                 "truncate -s +%u $o/section && llvm-objcopy --update-section=%s=$o/section $o/buster-cc.o $o/grown.o && "
                                 "clang $o/buster-cc-pad.o $o/grown.o -o $o/grown %s",
                                 directory, pad, growth[i].section, growth[i].bytes, growth[i].section, flags->link), "linking with extra cold text");
            uint64_t after[BUSTER_WFB_HOT_SYM_COUNT];
            if (!wfb_read_elf_hot_addrs(wfb_text("%s/grown", place), &functions, after, error, sizeof(error)))
            {
                wfb_corpora_die("%s: %s", place, error);
            }
            for (uint32_t k = 0u; k < functions.required; k += 1u)
            {
                if (before[k] != after[k])
                {
                    wfb_corpora_die("at p%s, %u more bytes in %s moved %s from %#llx to %#llx", pad, growth[i].bytes, growth[i].section, functions.names[k], (unsigned long long)before[k], (unsigned long long)after[k]);
                }
            }
        }
    }
    printf("buster-cc: %zu changes to cold text leave all %u addresses fixed at all %u pads\n", sizeof(growth) / sizeof(growth[0]), functions.required, BUSTER_WFS_PADS);
}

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
        // Check the head's layout once, even when comparing it with several old revisions.
        const bool layout = i == 0u && access(wfb_text("%s/src-head/src/buster/app/cc.ld", directory), F_OK) == 0;
        char* commands[BUSTER_BUILDS_COMMANDS];
        uint32_t count = 0u;
        // The longest first.
        for (uint32_t job = 0u; job < 4u * BUSTER_BUILDS_PADS; job += 1u)
        {
            const bool optimizing = job < 2u * BUSTER_BUILDS_PADS;
            const uint32_t side = job % 2u;
            commands[count] = wfs_driver(directory, wfs_sides[side], optimizing ? WFS_DRIVER_OPT : WFS_DRIVER_CC, &flags[side][optimizing ? 1u : 0u], wfs_pads[job / 2u % BUSTER_BUILDS_PADS],
                                         optimizing ? "buster-opt" : "buster-cc", layout && !optimizing && side == 1u);
            count += 1u;
        }
        for (uint32_t p = BUSTER_BUILDS_PADS; layout && p < BUSTER_WFS_PADS; p += 1u)
        {
            commands[count] = wfs_driver(directory, "head", WFS_DRIVER_CC, &flags[1][0], wfs_pads[p], "buster-cc", true);
            count += 1u;
        }
        commands[count] = linker_builder(directory, wfs_sides[0]);
        commands[count + 1u] = linker_builder(directory, wfs_sides[1]);
        wfs_expect(wfs_commands(commands, count + 2u) ? 0 : 1, "building both sides");
        if (layout)
        {
            builds_cold_text(directory, &flags[1][0]);
        }
        for (uint32_t side = 0u; side < 2u; side += 1u)
        {
            linker_build_places(directory, wfs_sides[side], "0", false);
            if (!layout || side == 0u)
            {
                wfs_side_places(directory, wfs_sides[side], (WfsPlaces){ .program = "buster-cc", .names = wfs_pads, .count = BUSTER_BUILDS_PADS, .set = &wfb_hot_driver });
            }
            wfs_side_places(directory, wfs_sides[side], (WfsPlaces){ .program = "buster-opt", .names = wfs_pads, .count = BUSTER_BUILDS_PADS, .set = &wfb_hot_optimizer });
            wfs_side_places(directory, wfs_sides[side], linker_places);
        }
    }
    printf("wf_bench --check-builds: --sweep and --linker can build %.9s beside %zu old revision%s\n", head, sizeof(builds_old) / sizeof(builds_old[0]),
           sizeof(builds_old) / sizeof(builds_old[0]) == 1u ? "" : "s");
    return 0;
}
