// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2027 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Shared hourly search scheduling and race-guard policy (#5715, G1).
// Pure zero-dependency ES module imported by both the Cloudflare Worker (worker.mjs)
// and the GitHub Actions guard CLI (guard.mjs) so both enforce identical rules.

export const RUN_TITLE_LEGACY = 'Hosted compiler search';
export const RUN_TITLE_PR_FIXTURES = 'Hosted compiler search (PR fixtures)';
export const RUN_TITLE_DRY_RUN = 'Hosted compiler search (dry run)';
export const RUN_TITLE_MANUAL_REPLAY = 'Hosted compiler search (manual replay)';
export const RUN_TITLE_SCHEDULED = 'Hosted compiler search (scheduled)';
export const RUN_TITLE_HOURLY_DISPATCH = 'Hosted compiler search (hourly dispatch)';
export const RUN_TITLE_MANUAL_FULL = 'Hosted compiler search (manual full)';

export const PLAN_JOB_NAME = 'Plan scheduled search slots and seeds';
export const REPORT_JOB_NAME = 'Deduplicate and report search candidates';
export const GUARD_JOB_NAME = 'Guard hourly search concurrency';

export const ACTIVE_STATUSES = new Set([
    'queued',
    'in_progress',
    'waiting',
    'requested',
    'pending',
]);

export const IN_PROGRESS_STATUSES = new Set([
    'in_progress',
]);

export const FULL_SEARCH_DISPATCH_TITLES = new Set([
    RUN_TITLE_HOURLY_DISPATCH,
    RUN_TITLE_MANUAL_FULL,
]);

export const DEFAULT_CONFIG = Object.freeze({
    repository: 'buster14a/buster',
    workflowFile: 'search.yml',
    ref: 'main',
    apiBase: 'https://api.github.com',
    perPage: 100,
    maxRunPages: 5,
    maxJobPages: 5,
    requestTimeoutMs: 10000,
    retryCount: 2,
    retryBaseDelayMs: 500,
});

export class SchedulerError extends Error
{
    constructor(message, status = 0)
    {
        super(message);
        this.name = 'SchedulerError';
        this.status = status;
    }
}

export function normalizeApiBase(apiBase)
{
    const raw = (apiBase || DEFAULT_CONFIG.apiBase).trim();
    return raw.endsWith('/') ? raw.slice(0, -1) : raw;
}

export function parseRepository(repository)
{
    const trimmed = (repository || '').trim();
    const parts = trimmed.split('/');
    if (parts.length !== 2 || !parts[0] || !parts[1])
    {
        throw new SchedulerError(`Invalid repository identifier: ${repository}`);
    }
    return { owner: parts[0], repo: parts[1], fullName: trimmed };
}

export function parseTimestampMs(iso)
{
    if (typeof iso !== 'string' || !iso)
    {
        throw new SchedulerError(`Missing or invalid timestamp: ${String(iso)}`);
    }
    const ms = Date.parse(iso);
    if (!Number.isFinite(ms))
    {
        throw new SchedulerError(`Unparseable timestamp: ${iso}`);
    }
    return ms;
}

export function utcHourKey(msOrIso)
{
    const ms = typeof msOrIso === 'number' ? msOrIso : parseTimestampMs(msOrIso);
    if (!Number.isFinite(ms))
    {
        throw new SchedulerError(`Invalid epoch timestamp: ${String(msOrIso)}`);
    }
    return new Date(ms).toISOString().slice(0, 13);
}

export function utcHourStartMs(msOrIso)
{
    const ms = typeof msOrIso === 'number' ? msOrIso : parseTimestampMs(msOrIso);
    if (!Number.isFinite(ms))
    {
        throw new SchedulerError(`Invalid epoch timestamp: ${String(msOrIso)}`);
    }
    return Math.floor(ms / 3600000) * 3600000;
}

/**
 * Classify whether a workflow run is a full hourly-eligible search on the target branch.
 *
 * Explicitly ignores:
 *   - non-target branches
 *   - pull_request fixture runs
 *   - workflow_dispatch dry runs
 *   - workflow_dispatch manual replays (explicit seed or non-default budget/slots)
 *   - unrecognized workflow_dispatch titles (cannot prove they were not dry runs)
 */
export function isFullSearchRun(run, targetBranch = DEFAULT_CONFIG.ref)
{
    if (!run || typeof run !== 'object')
    {
        return false;
    }
    if (run.head_branch !== targetBranch)
    {
        return false;
    }
    const event = run.event;
    const title = typeof run.display_title === 'string' ? run.display_title : '';
    if (event === 'pull_request')
    {
        return false;
    }
    if (title === RUN_TITLE_PR_FIXTURES || title === RUN_TITLE_DRY_RUN || title === RUN_TITLE_MANUAL_REPLAY)
    {
        return false;
    }
    if (event === 'schedule')
    {
        return title === '' || title === RUN_TITLE_LEGACY || title === RUN_TITLE_SCHEDULED;
    }
    if (event === 'workflow_dispatch')
    {
        return FULL_SEARCH_DISPATCH_TITLES.has(title);
    }
    return false;
}

/**
 * Verify from a completed/success run's jobs list that it actually executed a full search
 * (and was not guard-skipped or PR-fixture-only).
 */
export function jobsConfirmFullSearchCoverage(jobs)
{
    if (!Array.isArray(jobs))
    {
        return false;
    }
    let planSucceeded = false;
    let reportSucceeded = false;
    for (const job of jobs)
    {
        if (!job || typeof job !== 'object')
        {
            continue;
        }
        if (job.name === PLAN_JOB_NAME)
        {
            if (job.conclusion === 'skipped')
            {
                return false;
            }
            if (job.status === 'completed' && job.conclusion === 'success')
            {
                planSucceeded = true;
            }
        }
        else if (job.name === REPORT_JOB_NAME)
        {
            if (job.conclusion === 'skipped')
            {
                return false;
            }
            if (job.status === 'completed' && job.conclusion === 'success')
            {
                reportSucceeded = true;
            }
        }
    }
    return planSucceeded && reportSucceeded;
}

function isRetryableStatus(status)
{
    return status === 429 || (status >= 500 && status <= 599);
}

function defaultSleep(ms)
{
    return new Promise((resolve) => setTimeout(resolve, ms));
}

function githubHeaders(token)
{
    return {
        Accept: 'application/vnd.github+json',
        Authorization: `Bearer ${token}`,
        'User-Agent': 'buster-search-scheduler',
        'X-GitHub-Api-Version': '2022-11-28',
    };
}

function combineSignals(timeoutMs)
{
    if (typeof AbortSignal !== 'undefined' && typeof AbortSignal.timeout === 'function')
    {
        return AbortSignal.timeout(timeoutMs);
    }
    return undefined;
}

export async function githubGetJson(url, token, options = {})
{
    const fetchImpl = options.fetchImpl || fetch;
    const sleepImpl = options.sleepImpl || defaultSleep;
    const retryCount = options.retryCount ?? DEFAULT_CONFIG.retryCount;
    const retryBaseDelayMs = options.retryBaseDelayMs ?? DEFAULT_CONFIG.retryBaseDelayMs;
    const timeoutMs = options.requestTimeoutMs ?? DEFAULT_CONFIG.requestTimeoutMs;
    const allowNotFoundRetry = options.allowNotFoundRetry === true;

    let lastError = null;
    for (let attempt = 0; attempt <= retryCount; attempt += 1)
    {
        let response;
        try
        {
            response = await fetchImpl(url, {
                method: 'GET',
                headers: githubHeaders(token),
                redirect: 'error',
                signal: combineSignals(timeoutMs),
            });
        }
        catch (err)
        {
            lastError = new SchedulerError(`GET ${url} failed: ${err?.message || String(err)}`);
            if (attempt < retryCount)
            {
                await sleepImpl(retryBaseDelayMs * (2 ** attempt));
                continue;
            }
            throw lastError;
        }

        if (response.ok)
        {
            try
            {
                return await response.json();
            }
            catch (err)
            {
                throw new SchedulerError(`GET ${url} returned invalid JSON: ${err?.message || String(err)}`, response.status);
            }
        }

        const retryable = isRetryableStatus(response.status) || (allowNotFoundRetry && response.status === 404);
        let detail = '';
        try
        {
            const body = await response.text();
            detail = body ? `: ${body.slice(0, 240)}` : '';
        }
        catch
        {
            detail = '';
        }
        lastError = new SchedulerError(`GET ${url} returned HTTP ${response.status}${detail}`, response.status);
        if (retryable && attempt < retryCount)
        {
            await sleepImpl(retryBaseDelayMs * (2 ** attempt));
            continue;
        }
        throw lastError;
    }
    throw lastError || new SchedulerError(`GET ${url} failed`);
}

function validateRunObject(run, context)
{
    if (!run || typeof run !== 'object' || !Number.isInteger(run.id) || run.id <= 0)
    {
        throw new SchedulerError(`Malformed workflow run entry in ${context}`);
    }
    if (typeof run.status !== 'string' || !run.status)
    {
        throw new SchedulerError(`Workflow run ${run.id} missing status in ${context}`);
    }
    parseTimestampMs(run.created_at);
}

async function fetchRunsPage(url, token, options)
{
    const data = await githubGetJson(url, token, options);
    if (!data || typeof data !== 'object' || !Array.isArray(data.workflow_runs))
    {
        throw new SchedulerError(`Malformed workflow_runs payload from ${url}`);
    }
    if (typeof data.total_count !== 'number' || !Number.isFinite(data.total_count) || data.total_count < 0)
    {
        throw new SchedulerError(`Missing total_count in workflow_runs payload from ${url}`);
    }
    for (const run of data.workflow_runs)
    {
        validateRunObject(run, url);
    }
    return data;
}

export async function listRelevantRuns(config, token, targetHourStartMs, options = {})
{
    const apiBase = normalizeApiBase(config.apiBase);
    const { fullName } = parseRepository(config.repository);
    const workflow = encodeURIComponent(config.workflowFile);
    const branch = encodeURIComponent(config.ref);
    const perPage = config.perPage ?? DEFAULT_CONFIG.perPage;
    const maxRunPages = config.maxRunPages ?? DEFAULT_CONFIG.maxRunPages;
    // Keep a 1-hour safety buffer for minor API ordering jitter.
    const stopBeforeMs = targetHourStartMs - 3600000;

    const runsById = new Map();
    const recentRunIds = new Set();
    const baseRunsUrl = `${apiBase}/repos/${fullName}/actions/workflows/${workflow}/runs`;

    let reachedCutoff = false;
    for (let page = 1; page <= maxRunPages; page += 1)
    {
        const url = `${baseRunsUrl}?branch=${branch}&per_page=${perPage}&page=${page}`;
        const data = await fetchRunsPage(url, token, options);
        for (const run of data.workflow_runs)
        {
            runsById.set(run.id, run);
            recentRunIds.add(run.id);
        }
        if (data.workflow_runs.length < perPage)
        {
            if (recentRunIds.size < data.total_count)
            {
                throw new SchedulerError(`Workflow run listing incomplete on page ${page} (${recentRunIds.size}/${data.total_count} distinct runs)`);
            }
            reachedCutoff = true;
            break;
        }
        if (recentRunIds.size >= data.total_count)
        {
            reachedCutoff = true;
            break;
        }
        let oldestMs = Infinity;
        for (const run of data.workflow_runs)
        {
            const ms = parseTimestampMs(run.created_at);
            if (ms < oldestMs)
            {
                oldestMs = ms;
            }
        }
        if (oldestMs < stopBeforeMs)
        {
            reachedCutoff = true;
            break;
        }
    }

    if (!reachedCutoff)
    {
        throw new SchedulerError(`Workflow run listing exceeded ${maxRunPages} pages before reaching cutoff for ${utcHourKey(targetHourStartMs)}`);
    }

    // Explicitly query active statuses so a stalled older run pushed past recent pages is never missed.
    for (const status of ['in_progress', 'queued'])
    {
        const statusUrl = `${baseRunsUrl}?branch=${branch}&status=${status}&per_page=${perPage}&page=1`;
        const data = await fetchRunsPage(statusUrl, token, options);
        const activeIds = new Set();
        for (const run of data.workflow_runs)
        {
            activeIds.add(run.id);
            runsById.set(run.id, run);
        }
        if (activeIds.size < data.total_count)
        {
            throw new SchedulerError(`Active status=${status} run listing truncated (${activeIds.size}/${data.total_count})`);
        }
    }

    return Array.from(runsById.values());
}

function validateJobObject(job, runId)
{
    if (!job || typeof job !== 'object' || !Number.isInteger(job.id) || job.id <= 0)
    {
        throw new SchedulerError(`Malformed job entry for run ${runId}`);
    }
    if (typeof job.name !== 'string' || !job.name)
    {
        throw new SchedulerError(`Job ${job.id} missing name for run ${runId}`);
    }
    if (typeof job.status !== 'string' || !job.status)
    {
        throw new SchedulerError(`Job ${job.id} missing status for run ${runId}`);
    }
    if (job.status === 'completed' && (typeof job.conclusion !== 'string' || !job.conclusion))
    {
        throw new SchedulerError(`Completed job ${job.id} missing conclusion for run ${runId}`);
    }
}

export async function listRunJobs(config, token, runId, options = {})
{
    const apiBase = normalizeApiBase(config.apiBase);
    const { fullName } = parseRepository(config.repository);
    const perPage = config.perPage ?? DEFAULT_CONFIG.perPage;
    const maxJobPages = config.maxJobPages ?? DEFAULT_CONFIG.maxJobPages;

    const jobs = [];
    const seenIds = new Set();
    for (let page = 1; page <= maxJobPages; page += 1)
    {
        const url = `${apiBase}/repos/${fullName}/actions/runs/${runId}/jobs?per_page=${perPage}&page=${page}`;
        const data = await githubGetJson(url, token, options);
        if (!data || typeof data !== 'object' || !Array.isArray(data.jobs))
        {
            throw new SchedulerError(`Malformed jobs payload for run ${runId}`);
        }
        if (typeof data.total_count !== 'number' || !Number.isFinite(data.total_count) || data.total_count < 0)
        {
            throw new SchedulerError(`Missing total_count in jobs payload for run ${runId}`);
        }
        for (const job of data.jobs)
        {
            validateJobObject(job, runId);
            if (!seenIds.has(job.id))
            {
                seenIds.add(job.id);
                jobs.push(job);
            }
        }
        if (data.jobs.length < perPage)
        {
            if (seenIds.size < data.total_count)
            {
                throw new SchedulerError(`Jobs listing incomplete for run ${runId} (${seenIds.size}/${data.total_count})`);
            }
            return jobs;
        }
        if (seenIds.size >= data.total_count)
        {
            return jobs;
        }
    }
    throw new SchedulerError(`Jobs listing exceeded ${maxJobPages} pages for run ${runId}`);
}

export async function getWorkflowRun(config, token, runId, options = {})
{
    const apiBase = normalizeApiBase(config.apiBase);
    const { fullName } = parseRepository(config.repository);
    const url = `${apiBase}/repos/${fullName}/actions/runs/${runId}`;
    const run = await githubGetJson(url, token, {
        ...options,
        allowNotFoundRetry: true,
    });
    validateRunObject(run, url);
    return run;
}

/**
 * Decide whether the Cloudflare Worker should dispatch a default hourly search run.
 *
 * Skips when any full search on the target branch is:
 *   - queued / waiting / requested / pending / in_progress (in any hour), OR
 *   - completed/success in targetHour with confirmed plan + report execution (not guard-skipped).
 */
export async function evaluateWorkerDecision(config, token, nowMs, options = {})
{
    const targetHour = utcHourKey(nowMs);
    const targetHourStart = utcHourStartMs(nowMs);
    const runs = await listRelevantRuns(config, token, targetHourStart, options);

    // Sort newest first so active checks and job checks are deterministic.
    runs.sort((a, b) => b.id - a.id);

    for (const run of runs)
    {
        if (!isFullSearchRun(run, config.ref))
        {
            continue;
        }
        if (ACTIVE_STATUSES.has(run.status))
        {
            return {
                action: 'skip',
                reason: `active_${run.status}`,
                targetHour,
                coveringRunId: run.id,
            };
        }
    }

    for (const run of runs)
    {
        if (!isFullSearchRun(run, config.ref))
        {
            continue;
        }
        if (run.status === 'completed' && run.conclusion === 'success' && utcHourKey(run.created_at) === targetHour)
        {
            const jobs = await listRunJobs(config, token, run.id, options);
            if (jobsConfirmFullSearchCoverage(jobs))
            {
                return {
                    action: 'skip',
                    reason: 'covered_this_hour',
                    targetHour,
                    coveringRunId: run.id,
                };
            }
        }
    }

    return {
        action: 'dispatch',
        reason: 'hour_uncovered',
        targetHour,
        coveringRunId: null,
    };
}

/**
 * Decide whether the serialized search.yml guard job should allow this run to fan out.
 *
 * Excludes selfRunId. Ignores queued runs because duplicate waiters sit behind our
 * workflow-level concurrency lock. Skips if another full search is already in_progress
 * OR already completed/success with confirmed plan + report in this run's own UTC hour.
 */
export async function evaluateGuardDecision(config, token, selfRunId, options = {})
{
    if (!Number.isInteger(selfRunId) || selfRunId <= 0)
    {
        throw new SchedulerError(`Invalid selfRunId: ${String(selfRunId)}`);
    }

    const selfRun = await getWorkflowRun(config, token, selfRunId, options);
    const targetHour = utcHourKey(selfRun.created_at);
    const targetHourStart = utcHourStartMs(selfRun.created_at);
    const runs = await listRelevantRuns(config, token, targetHourStart, options);

    runs.sort((a, b) => b.id - a.id);

    for (const run of runs)
    {
        if (run.id === selfRunId || !isFullSearchRun(run, config.ref))
        {
            continue;
        }
        if (IN_PROGRESS_STATUSES.has(run.status))
        {
            return {
                proceed: false,
                reason: 'other_run_in_progress',
                targetHour,
                coveringRunId: run.id,
            };
        }
    }

    for (const run of runs)
    {
        if (run.id === selfRunId || !isFullSearchRun(run, config.ref))
        {
            continue;
        }
        if (run.status === 'completed' && run.conclusion === 'success' && utcHourKey(run.created_at) === targetHour)
        {
            const jobs = await listRunJobs(config, token, run.id, options);
            if (jobsConfirmFullSearchCoverage(jobs))
            {
                return {
                    proceed: false,
                    reason: 'covered_this_hour',
                    targetHour,
                    coveringRunId: run.id,
                };
            }
        }
    }

    return {
        proceed: true,
        reason: 'admitted',
        targetHour,
        coveringRunId: null,
    };
}

/**
 * Dispatch search.yml on main with workflow defaults (no custom inputs).
 * Never blindly retries POST to avoid duplicate dispatches on lost responses.
 */
export async function dispatchDefaultSearch(config, token, options = {})
{
    const fetchImpl = options.fetchImpl || fetch;
    const timeoutMs = options.requestTimeoutMs ?? DEFAULT_CONFIG.requestTimeoutMs;
    const apiBase = normalizeApiBase(config.apiBase);
    const { fullName } = parseRepository(config.repository);
    const workflow = encodeURIComponent(config.workflowFile);
    const url = `${apiBase}/repos/${fullName}/actions/workflows/${workflow}/dispatches`;

    const response = await fetchImpl(url, {
        method: 'POST',
        headers: {
            ...githubHeaders(token),
            'Content-Type': 'application/json',
        },
        body: JSON.stringify({ ref: config.ref }),
        redirect: 'error',
        signal: combineSignals(timeoutMs),
    });

    if (!response.ok)
    {
        let detail = '';
        try
        {
            const body = await response.text();
            detail = body ? `: ${body.slice(0, 240)}` : '';
        }
        catch
        {
            detail = '';
        }
        throw new SchedulerError(`POST ${url} returned HTTP ${response.status}${detail}`, response.status);
    }

    return { dispatched: true, status: response.status };
}
