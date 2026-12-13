// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// For wf_graft_gates --mutate --alternate-stat through the server (docs/commands/graft.md), compiled with
// -DGRAFT_SCALE=3 -DGRAFT_WIDE '-DGRAFT_NAME="graft"': every body depends on a macro that only the command line
// defines, and none would fail to compile without it. The server's engine once kept pointers to the bytes of the
// command it was set up with after that command was freed; a later command of another length left the macros
// undefined, and a body compiled alone took its other branch (buster#4991).
#ifndef GRAFT_SCALE
#define GRAFT_SCALE 1
#endif

static int scaled(int v)
{
    int r = v * GRAFT_SCALE;
    r += 2;
    return r;
}

static int widened(int v)
{
    int r = v;
#ifdef GRAFT_WIDE
    r = r * 16 + 5;
#else
    r = r - 9;
#endif
    r ^= 3;
    return r;
}

static int named(int at)
{
#ifdef GRAFT_NAME
    static const char name[] = GRAFT_NAME;
#else
    static const char name[] = "none!";
#endif
    int i = at % 5;
    if (i < 0) i += 5;
    return name[i];
}

int main(int argc, char** argv)
{
    (void)argv;
    int sum = scaled(argc + 6) + widened(argc + 2) + named(argc);
    sum += 1;
    return sum == 23 + 54 + 'r' + 1 ? 0 : 1;
}
