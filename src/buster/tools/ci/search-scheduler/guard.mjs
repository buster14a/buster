// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2027 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// CLI entrypoint for the race-safe hourly guard job in .github/workflows/search.yml (#5715, G1).
// Uses the same shared policy module as the Cloudflare Worker so both classify full searches
// and verify coverage identically. Fails closed (non-zero exit) on API errors.

import { appendFileSync } from 'node:fs';
import {
    DEFAULT_CONFIG,
    SchedulerError,
    evaluateGuardDecision,
    normalizeApiBase,
    parseRepository,
} from './policy.mjs';

function appendIfSet(path, content)
{
    if (path)
    {
        appendFileSync(path, content, 'utf8');
    }
}

async function main()
{
    const token = (process.env.GH_TOKEN || process.env.GITHUB_TOKEN || '').trim();
    if (!token)
    {
        throw new SchedulerError('Missing GH_TOKEN for search hourly guard');
    }

    const runIdRaw = (process.env.GITHUB_RUN_ID || '').trim();
    if (!/^\d+$/.test(runIdRaw))
    {
        throw new SchedulerError(`Invalid GITHUB_RUN_ID: ${runIdRaw}`);
    }
    const selfRunId = Number(runIdRaw);

    const config = {
        repository: process.env.GITHUB_REPOSITORY || DEFAULT_CONFIG.repository,
        workflowFile: process.env.GITHUB_WORKFLOW_FILE || DEFAULT_CONFIG.workflowFile,
        ref: process.env.SEARCH_GUARD_REF || DEFAULT_CONFIG.ref,
        apiBase: normalizeApiBase(process.env.GITHUB_API_BASE || DEFAULT_CONFIG.apiBase),
        perPage: DEFAULT_CONFIG.perPage,
        maxRunPages: DEFAULT_CONFIG.maxRunPages,
        maxJobPages: DEFAULT_CONFIG.maxJobPages,
        requestTimeoutMs: DEFAULT_CONFIG.requestTimeoutMs,
        retryCount: 3,
        retryBaseDelayMs: 1000,
    };
    parseRepository(config.repository);

    const decision = await evaluateGuardDecision(config, token, selfRunId);
    const covering = decision.coveringRunId === null ? '' : String(decision.coveringRunId);
    appendIfSet(
        process.env.GITHUB_OUTPUT,
        `proceed=${decision.proceed ? 'true' : 'false'}\n`
        + `reason=${decision.reason}\n`
        + `target_hour=${decision.targetHour}\n`
        + `covering_run_id=${covering}\n`,
    );
    const summaryLine = decision.proceed
        ? `Hourly search guard admitted run ${selfRunId} for ${decision.targetHour}Z (${decision.reason}).\n`
        : `Hourly search guard skipped duplicate run ${selfRunId} for ${decision.targetHour}Z (${decision.reason}, covering run ${covering}).\n`;
    appendIfSet(process.env.GITHUB_STEP_SUMMARY, summaryLine);
    console.log(JSON.stringify({
        component: 'buster-search-guard',
        runId: selfRunId,
        ...decision,
    }));
}

main().catch((err) =>
{
    console.error(`search-guard: FAIL closed: ${err?.message || String(err)}`);
    process.exitCode = 1;
});
