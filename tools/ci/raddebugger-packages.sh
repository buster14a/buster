#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
# #3880's system packages for the RAD Debugger's Linux build (test-raddebugger): pkg-config and the development
# packages build.sh names, whose X11, Xext, Xfixes, Xrandr, GL, EGL and FreeType raddbg compiles and links against. On a
# GitHub-hosted runner each must be the pinned version, which tools/ci/setup-hosted.sh installs from the offline bundle
# (tools/ci/hosted-offline.sh's list): a different one fails, to be pinned again here. Elsewhere, a host where pkg-config
# doesn't find the libraries exits 77, the inventory's skip, after saying so; the versions found are printed on
# standard error, for the log's provenance.
set -euo pipefail
# Ubuntu 26.04's, as its archive published them on 2026-12-01.
pinned=(
    pkg-config=2.5.1-4
    libfreetype-dev=2.14.2+dfsg-1ubuntu0.2
    libx11-dev=2:1.8.13-1ubuntu0.1
    libxext-dev=2:1.3.4-1build3
    libxfixes-dev=1:6.0.0-2build2
    libxrandr-dev=2:1.5.4-1build1
    libgl-dev=1.7.0-3
    libegl-dev=1.7.0-3
)
modules=(x11 xext xfixes xrandr gl egl freetype2)
hosted=false
if [ "${RUNNER_ENVIRONMENT:-}" = github-hosted ]; then hosted=true; fi
if [ "$hosted" = true ]; then
    wrong=0
    for entry in "${pinned[@]}"; do
        package=${entry%%=*}
        version=$(dpkg-query -W -f='${Version}' "$package" 2> /dev/null || true)
        printf 'raddebugger-packages.sh: %s %s\n' "$package" "${version:-(not installed)}" >&2
        if [ "$version" != "${entry#*=}" ]; then
            printf 'raddebugger-packages.sh: %s is %s, not the pinned %s: pin it again in tools/ci/raddebugger-packages.sh\n' "$package" "${version:-not installed}" "${entry#*=}" >&2
            wrong=$((wrong + 1))
        fi
    done
    [ "$wrong" -eq 0 ] || exit 1
fi
if ! command -v pkg-config > /dev/null 2>&1 || ! pkg-config --exists "${modules[@]}"; then
    if [ "$hosted" = true ]; then
        printf 'raddebugger-packages.sh: pkg-config does not find %s on this hosted runner\n' "${modules[*]}" >&2
        exit 1
    fi
    printf 'SKIP: the RAD Debugger'"'"'s raddbg needs pkg-config and the X11, Xext, Xfixes, Xrandr, GL, EGL and FreeType development packages (Ubuntu: %s; Arch: libx11 libxext libxfixes libxrandr libglvnd freetype2), which this host lacks\n' "${pinned[*]%%=*}" >&2
    exit 77
fi
for module in "${modules[@]}"; do
    printf 'raddebugger-packages.sh: %s %s\n' "$module" "$(pkg-config --modversion "$module")" >&2
done
if [ "$hosted" = false ] && command -v pacman > /dev/null 2>&1; then
    printf 'raddebugger-packages.sh: %s\n' "$(LC_ALL=C pacman -Q libx11 libxext libxfixes libxrandr libglvnd freetype2 2> /dev/null | tr '\n' ' ')" >&2
fi
