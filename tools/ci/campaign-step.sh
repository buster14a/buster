#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# GitHub's custom shell passes its unmodified step script as the one argument.
# campaign.c owns the deadline, raw output, signals and descendant cleanup.
set -euo pipefail
[ "$#" -eq 1 ]
script=$(readlink -f -- "$1")
cd -- "${BUSTER_CAMPAIGN_TREE:?}"
if [ -z "${BUSTER_CAMPAIGN_CASE:-}" ]; then
    # Preparation only. Existing build-budget/parallel already supervise their
    # descendants, and the preparation job keeps its existing hard limit.
    export RUNNER_TEMP="${BUSTER_CAMPAIGN_DIRECTORY:?}/prepare-tmp"
    exec bash --noprofile --norc -eo pipefail "$script"
fi
export RUNNER_TEMP="${BUSTER_CAMPAIGN_TEMP:?}"
# Buster can hand address-space teardown to an orphan at process exit. Do
# that work in the measured command so it cannot overlap the next sample.
export BUSTER_EXIT_HELPER=0
[[ "$BUSTER_CAMPAIGN_CASE" =~ ^c[0-9]{3}$ ]]
retained="$RUNNER_TEMP/$BUSTER_CAMPAIGN_CASE.command.sh"
# Keep the actual GitHub-generated script, not only its transient argv path.
# noclobber also refuses a pre-existing symlink or partial same-attempt script.
(set -o noclobber; cat -- "$script" > "$retained")
digest=$(sha256sum < "$retained" | cut -d' ' -f1)
exec "${BUSTER_CAMPAIGN_TOOL:?}" step \
    "${BUSTER_CAMPAIGN_DIRECTORY:?}/contract.json" "$BUSTER_CAMPAIGN_DIRECTORY/state" \
    "${BUSTER_CAMPAIGN_BLOCK:?}" "${BUSTER_CAMPAIGN_ATTEMPT:?}" "$BUSTER_CAMPAIGN_CASE" \
    -- bash --noprofile --norc -eo pipefail -c \
    'printf "%s  %s\n" "$2" "$1" | sha256sum --check --status; printf "BUSTER_CAMPAIGN_SCRIPT %s\n" "$2"; exec bash --noprofile --norc -eo pipefail "$1"' \
    campaign-step "$retained" "$digest"
