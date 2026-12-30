// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Where a revision has the files of the programs that ship, for the tools that build two of them (#6269): same-code.c and
// wf_bench's --sweep, --linker, --check-builds and --build-times. A revision from before Mod 2 of docs/structure.md has its
// files in other places and calls the drivers by other names.
//
// BUSTER_REVISION_PLACES is a command for a shell in the revision's tree. It sets
//
//   rev_cc rev_opt rev_cxx rev_ld rev_ldc   the programs' files, from which one compile makes each: buster-ld's is in src/buster/unity/ since Mod 4
//   rev_flags                               the drivers' flags, a line for each driver
//   rev_name                                what the drivers' names begin with there
//   rev_pad                                 the padding that a comparison puts in front of a program's code
//   rev_cache                               the directory of build.sh's compiled helpers, in the user's cache
//
// It goes when no comparison reaches back that far any more.
#pragma once

#define BUSTER_REVISION_PLACES                                                                                                                                                \
    "{ if [ -e src/buster/app/cc.c ]; then "                                                                                                                                  \
    "rev_cc=src/buster/app/cc.c rev_opt=src/buster/app/opt.c rev_cxx=src/buster/app/cxx.c rev_ldc=src/buster/app/ldc.c "                                                      \
    "rev_ld=src/buster/unity/buster-ld.c; [ -e $rev_ld ] || rev_ld=src/buster/app/ld.c; "                                                                                     \
    "rev_flags=src/buster/app/drivers.flags rev_name=buster- rev_pad=src/buster/tools/dev/pad.c rev_cache=ci-tools-2; else "                                                  \
    "rev_cc=tools/wavefront/wf_cc.c rev_opt=tools/wavefront/wf_opt_cc.c rev_cxx=tools/wavefront/wf_cxx.c rev_ld=src/buster/compiler/buster_ld.c "                              \
    "rev_ldc=src/buster/compiler/buster_ld_client.c rev_flags=tools/wavefront/drivers.flags rev_name=buster-wf- rev_pad=tools/wavefront/wf_pad.c rev_cache=ci-tools; fi; } "

// The flags of a driver, `cc`, `opt` or `cxx`, from the revision's list: those that compile it, or those that link it.
#define BUSTER_REVISION_FLAGS(DRIVER, STEP) "$(sed -n \"s/^${rev_name}" DRIVER " " STEP " //p\" $rev_flags)"
