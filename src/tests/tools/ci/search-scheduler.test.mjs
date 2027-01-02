// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2027 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Mock tests for the hourly search.yml Cloudflare Worker and race-safe guard (#5715, G1):
//   - Run classification (PR fixtures, dry runs, manual replays, manual full, scheduled, legacy, bot dispatch)
//   - Guard-skipped vs real completed coverage verification via jobs API
//   - GitHub App JWT signing (both PKCS#1 from GitHub and PKCS#8, plus escaped \n) and repo-only token scoping
//   - Worker dispatch with defaults only, active/covered skips, pagination, and API failure fail-closed behavior
//   - Race simulations: late cron vs :25 worker, cross-hour wait, duplicate dispatches, concurrent manual full,
//     previous-hour delayed run overlapping :25 vs delayed into current hour, guard-skip + failed real run
//   - End-to-end guard.mjs CLI test against a loopback HTTP mock server (including fail-closed exit 1)
//   - Workflow YAML & wrangler.toml structural pins (keep :11 cron, worker at :25 UTC, guard before fan-out,
//     manual replay isolation, no public HTTP trigger route)

import assert from 'node:assert/strict';
import { execFile } from 'node:child_process';
import crypto from 'node:crypto';
import { mkdtempSync, readFileSync, rmSync } from 'node:fs';
import http from 'node:http';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { test } from 'node:test';
import { promisify } from 'node:util';

import {
    PLAN_JOB_NAME,
    REPORT_JOB_NAME,
    RUN_TITLE_DRY_RUN,
    RUN_TITLE_HOURLY_DISPATCH,
    RUN_TITLE_LEGACY,
    RUN_TITLE_MANUAL_FULL,
    RUN_TITLE_MANUAL_REPLAY,
    RUN_TITLE_PR_FIXTURES,
    RUN_TITLE_SCHEDULED,
    evaluateGuardDecision,
    evaluateWorkerDecision,
    isFullSearchRun,
    jobsConfirmFullSearchCoverage,
} from '../../../buster/tools/ci/search-scheduler/policy.mjs';
import worker, {
    createGitHubAppJwt,
    runScheduledCheck,
} from '../../../buster/tools/ci/search-scheduler/worker.mjs';

const execFileAsync = promisify(execFile);

const TEST_KEYS = crypto.generateKeyPairSync('rsa', {
    modulusLength: 2048,
    publicKeyEncoding: { type: 'spki', format: 'pem' },
    privateKeyEncoding: { type: 'pkcs8', format: 'pem' },
});
const TEST_PKCS1_PEM = crypto.createPrivateKey(TEST_KEYS.privateKey).export({
    type: 'pkcs1',
    format: 'pem',
});

const BASE_CONFIG = {
    repository: 'buster14a/buster',
    workflowFile: 'search.yml',
    ref: 'main',
    apiBase: 'https://api.github.test',
    perPage: 100,
    maxRunPages: 5,
    maxJobPages: 5,
    requestTimeoutMs: 5000,
    retryCount: 2,
    retryBaseDelayMs: 0,
};

function makeEnv(overrides = {})
{
    return {
        GITHUB_REPOSITORY: 'buster14a/buster',
        GITHUB_WORKFLOW_FILE: 'search.yml',
        GITHUB_REF: 'main',
        GITHUB_API_BASE: 'https://api.github.test',
        GITHUB_APP_ID: '123456',
        GITHUB_APP_INSTALLATION_ID: '789012',
        GITHUB_APP_PRIVATE_KEY: TEST_PKCS1_PEM,
        ...overrides,
    };
}

function makeRun(id, overrides = {})
{
    return {
        id,
        event: 'schedule',
        display_title: RUN_TITLE_SCHEDULED,
        head_branch: 'main',
        status: 'completed',
        conclusion: 'success',
        created_at: '2027-01-02T10:11:00Z',
        ...overrides,
    };
}

function fullJobs()
{
    return [
        { id: 1001, name: 'Guard hourly search concurrency', status: 'completed', conclusion: 'success' },
        { id: 1002, name: 'Hosted search fixtures and planted-fault proof', status: 'completed', conclusion: 'success' },
        { id: 1003, name: PLAN_JOB_NAME, status: 'completed', conclusion: 'success' },
        { id: 1004, name: 'Search slot 0 (spare=0)', status: 'completed', conclusion: 'success' },
        { id: 1005, name: REPORT_JOB_NAME, status: 'completed', conclusion: 'success' },
    ];
}

function skippedJobs()
{
    return [
        { id: 2001, name: 'Guard hourly search concurrency', status: 'completed', conclusion: 'success' },
        { id: 2002, name: 'Hosted search fixtures and planted-fault proof', status: 'completed', conclusion: 'skipped' },
        { id: 2003, name: PLAN_JOB_NAME, status: 'completed', conclusion: 'skipped' },
        { id: 2004, name: REPORT_JOB_NAME, status: 'completed', conclusion: 'skipped' },
    ];
}

function jsonResponse(body, status = 200)
{
    return new Response(JSON.stringify(body), {
        status,
        headers: { 'content-type': 'application/json' },
    });
}

function makeMockFetch({
    runs = [],
    runPages = null,
    jobsByRunId = {},
    runsById = {},
    tokenResponse = { token: 'ghs_mock_token', permissions: { actions: 'write' } },
    dispatchStatus = 204,
    handler = null,
} = {})
{
    const requests = [];
    const fetchImpl = async (url, init = {}) =>
    {
        const urlStr = String(url);
        const method = init.method || 'GET';
        const bodyText = init.body ? String(init.body) : '';
        requests.push({ url: urlStr, method, headers: init.headers || {}, body: bodyText });

        if (handler)
        {
            const custom = await handler(urlStr, init, requests);
            if (custom)
            {
                return custom;
            }
        }

        const parsed = new URL(urlStr);
        if (method === 'POST' && parsed.pathname === '/app/installations/789012/access_tokens')
        {
            return jsonResponse(tokenResponse, 201);
        }
        if (method === 'POST' && parsed.pathname === '/repos/buster14a/buster/actions/workflows/search.yml/dispatches')
        {
            return dispatchStatus === 204
                ? new Response(null, { status: 204 })
                : jsonResponse({ message: 'dispatch failed' }, dispatchStatus);
        }
        if (method === 'GET' && parsed.pathname === '/repos/buster14a/buster/actions/workflows/search.yml/runs')
        {
            const statusFilter = parsed.searchParams.get('status');
            const page = Number(parsed.searchParams.get('page') || '1');
            if (statusFilter)
            {
                const filtered = runs.filter((r) => r.status === statusFilter);
                return jsonResponse({ total_count: filtered.length, workflow_runs: filtered });
            }
            if (runPages)
            {
                const p = runPages[page - 1] || { total_count: 0, workflow_runs: [] };
                return jsonResponse(p);
            }
            return jsonResponse({ total_count: runs.length, workflow_runs: runs });
        }
        const jobsMatch = parsed.pathname.match(/^\/repos\/buster14a\/buster\/actions\/runs\/(\d+)\/jobs$/);
        if (method === 'GET' && jobsMatch)
        {
            const id = Number(jobsMatch[1]);
            const entry = jobsByRunId[id];
            if (Array.isArray(entry))
            {
                return jsonResponse({ total_count: entry.length, jobs: entry });
            }
            if (entry && typeof entry === 'object' && entry.pages)
            {
                const page = Number(parsed.searchParams.get('page') || '1');
                return jsonResponse(entry.pages[page - 1] || { total_count: 0, jobs: [] });
            }
            return jsonResponse({ total_count: 0, jobs: [] });
        }
        const runMatch = parsed.pathname.match(/^\/repos\/buster14a\/buster\/actions\/runs\/(\d+)$/);
        if (method === 'GET' && runMatch)
        {
            const id = Number(runMatch[1]);
            const found = runsById[id] || runs.find((r) => r.id === id);
            if (!found)
            {
                return jsonResponse({ message: 'Not Found' }, 404);
            }
            return jsonResponse(found);
        }
        throw new Error(`Unexpected mock fetch: ${method} ${urlStr}`);
    };
    return { fetchImpl, requests };
}

function verifyJwt(jwt, publicKeyPem, expectedIss)
{
    const parts = jwt.split('.');
    assert.equal(parts.length, 3);
    const header = JSON.parse(Buffer.from(parts[0], 'base64url').toString('utf8'));
    const payload = JSON.parse(Buffer.from(parts[1], 'base64url').toString('utf8'));
    assert.equal(header.alg, 'RS256');
    assert.equal(payload.iss, expectedIss);
    assert.ok(payload.exp > payload.iat);
    assert.ok(payload.exp - payload.iat <= 600);
    const ok = crypto.verify(
        'RSA-SHA256',
        Buffer.from(`${parts[0]}.${parts[1]}`),
        publicKeyPem,
        Buffer.from(parts[2], 'base64url'),
    );
    assert.equal(ok, true, 'JWT RS256 signature must verify against public key');
    return payload;
}

test('run classification ignores PR fixtures, dry runs, manual replays, non-main branches and unknown dispatches', () =>
{
    assert.equal(isFullSearchRun(makeRun(1, { event: 'schedule', display_title: RUN_TITLE_SCHEDULED })), true);
    assert.equal(isFullSearchRun(makeRun(2, { event: 'schedule', display_title: RUN_TITLE_LEGACY })), true);
    assert.equal(isFullSearchRun(makeRun(3, { event: 'schedule', display_title: '' })), true);
    assert.equal(isFullSearchRun(makeRun(4, { event: 'workflow_dispatch', display_title: RUN_TITLE_HOURLY_DISPATCH })), true);
    assert.equal(isFullSearchRun(makeRun(5, { event: 'workflow_dispatch', display_title: RUN_TITLE_MANUAL_FULL })), true);

    assert.equal(isFullSearchRun(makeRun(6, { event: 'pull_request', display_title: RUN_TITLE_PR_FIXTURES })), false);
    assert.equal(isFullSearchRun(makeRun(7, { event: 'pull_request', display_title: RUN_TITLE_SCHEDULED })), false);
    assert.equal(isFullSearchRun(makeRun(8, { event: 'workflow_dispatch', display_title: RUN_TITLE_DRY_RUN })), false);
    assert.equal(isFullSearchRun(makeRun(9, { event: 'workflow_dispatch', display_title: RUN_TITLE_MANUAL_REPLAY })), false);
    assert.equal(isFullSearchRun(makeRun(10, { event: 'workflow_dispatch', display_title: RUN_TITLE_LEGACY })), false);
    assert.equal(isFullSearchRun(makeRun(11, { event: 'workflow_dispatch', display_title: '' })), false);
    assert.equal(isFullSearchRun(makeRun(12, { head_branch: 'feature/branch' })), false);
});

test('jobsConfirmFullSearchCoverage accepts real completed runs and rejects guard-skipped or incomplete runs', () =>
{
    assert.equal(jobsConfirmFullSearchCoverage(fullJobs()), true);
    assert.equal(jobsConfirmFullSearchCoverage(skippedJobs()), false);
    assert.equal(jobsConfirmFullSearchCoverage([
        { name: PLAN_JOB_NAME, status: 'completed', conclusion: 'success' },
        { name: REPORT_JOB_NAME, status: 'completed', conclusion: 'skipped' },
    ]), false);
    assert.equal(jobsConfirmFullSearchCoverage([
        { name: PLAN_JOB_NAME, status: 'completed', conclusion: 'failure' },
        { name: REPORT_JOB_NAME, status: 'completed', conclusion: 'success' },
    ]), false);
    assert.equal(jobsConfirmFullSearchCoverage([]), false);
});

test('GitHub App JWT supports PKCS#1, PKCS#8 and escaped newlines', async () =>
{
    const nowMs = Date.parse('2027-01-02T10:25:00Z');
    const jwtPkcs1 = await createGitHubAppJwt('123456', TEST_PKCS1_PEM, nowMs);
    verifyJwt(jwtPkcs1, TEST_KEYS.publicKey, '123456');

    const jwtPkcs8 = await createGitHubAppJwt('123456', TEST_KEYS.privateKey, nowMs);
    verifyJwt(jwtPkcs8, TEST_KEYS.publicKey, '123456');

    const escaped = TEST_PKCS1_PEM.replace(/\n/g, '\\n');
    const jwtEscaped = await createGitHubAppJwt('123456', escaped, nowMs);
    verifyJwt(jwtEscaped, TEST_KEYS.publicKey, '123456');

    await assert.rejects(() => createGitHubAppJwt('not-a-number', TEST_PKCS1_PEM, nowMs));
    await assert.rejects(() => createGitHubAppJwt('123456', 'invalid pem', nowMs));
});

test('worker mints repo-only actions:write token and dispatches defaults when hour is uncovered', async () =>
{
    const prevRun = makeRun(100, { created_at: '2027-01-02T09:11:00Z' });
    const prRun = makeRun(101, {
        event: 'pull_request',
        display_title: RUN_TITLE_PR_FIXTURES,
        status: 'in_progress',
        conclusion: null,
        created_at: '2027-01-02T10:20:00Z',
    });
    const dryRun = makeRun(102, {
        event: 'workflow_dispatch',
        display_title: RUN_TITLE_DRY_RUN,
        status: 'completed',
        conclusion: 'success',
        created_at: '2027-01-02T10:15:00Z',
    });
    const replayRun = makeRun(103, {
        event: 'workflow_dispatch',
        display_title: RUN_TITLE_MANUAL_REPLAY,
        status: 'completed',
        conclusion: 'success',
        created_at: '2027-01-02T10:18:00Z',
    });
    const failedCron = makeRun(104, {
        event: 'schedule',
        display_title: RUN_TITLE_SCHEDULED,
        status: 'completed',
        conclusion: 'failure',
        created_at: '2027-01-02T10:11:00Z',
    });
    const skippedDuplicate = makeRun(105, {
        event: 'schedule',
        display_title: RUN_TITLE_SCHEDULED,
        status: 'completed',
        conclusion: 'success',
        created_at: '2027-01-02T10:12:00Z',
    });

    const mock = makeMockFetch({
        runs: [prevRun, prRun, dryRun, replayRun, failedCron, skippedDuplicate],
        jobsByRunId: {
            100: fullJobs(),
            105: skippedJobs(),
        },
    });

    const result = await runScheduledCheck(makeEnv(), Date.parse('2027-01-02T10:25:00Z'), {
        fetchImpl: mock.fetchImpl,
        retryBaseDelayMs: 0,
    });

    assert.equal(result.action, 'dispatch');
    assert.equal(result.dispatched, true);
    assert.equal(result.dispatchStatus, 204);
    assert.equal(result.targetHour, '2027-01-02T10');

    const tokenReq = mock.requests.find((r) => r.url.endsWith('/access_tokens'));
    assert.ok(tokenReq);
    assert.equal(tokenReq.method, 'POST');
    assert.deepEqual(JSON.parse(tokenReq.body), {
        repositories: ['buster'],
        permissions: { actions: 'write' },
    });
    const bearerJwt = tokenReq.headers.Authorization.replace(/^Bearer /, '');
    verifyJwt(bearerJwt, TEST_KEYS.publicKey, '123456');

    const dispatchReqs = mock.requests.filter((r) => r.url.endsWith('/dispatches'));
    assert.equal(dispatchReqs.length, 1);
    assert.deepEqual(JSON.parse(dispatchReqs[0].body), { ref: 'main' });
});

test('worker skips when a full search is active in any state or already covered this hour', async () =>
{
    for (const status of ['queued', 'in_progress', 'waiting', 'requested', 'pending'])
    {
        const mock = makeMockFetch({
            runs: [makeRun(200, { status, conclusion: null, created_at: '2027-01-02T09:50:00Z' })],
        });
        const res = await evaluateWorkerDecision(BASE_CONFIG, 'tok', Date.parse('2027-01-02T10:25:00Z'), {
            fetchImpl: mock.fetchImpl,
            retryBaseDelayMs: 0,
        });
        assert.equal(res.action, 'skip', `status=${status} must skip`);
        assert.equal(res.reason, `active_${status}`);
        assert.equal(res.coveringRunId, 200);
    }

    for (const title of [RUN_TITLE_SCHEDULED, RUN_TITLE_LEGACY, RUN_TITLE_HOURLY_DISPATCH, RUN_TITLE_MANUAL_FULL])
    {
        const event = (title === RUN_TITLE_SCHEDULED || title === RUN_TITLE_LEGACY) ? 'schedule' : 'workflow_dispatch';
        const mock = makeMockFetch({
            runs: [makeRun(210, { event, display_title: title, created_at: '2027-01-02T10:11:00Z' })],
            jobsByRunId: { 210: fullJobs() },
        });
        const res = await evaluateWorkerDecision(BASE_CONFIG, 'tok', Date.parse('2027-01-02T10:25:00Z'), {
            fetchImpl: mock.fetchImpl,
            retryBaseDelayMs: 0,
        });
        assert.equal(res.action, 'skip', `title=${title} must skip`);
        assert.equal(res.reason, 'covered_this_hour');
        assert.equal(res.coveringRunId, 210);
    }
});

test('worker handles multi-page workflow_runs and jobs pagination', async () =>
{
    const page1 = [];
    for (let i = 0; i < 100; i += 1)
    {
        page1.push(makeRun(500 - i, {
            event: 'workflow_dispatch',
            display_title: RUN_TITLE_DRY_RUN,
            created_at: `2027-01-02T10:${String(24 - Math.floor(i / 5)).padStart(2, '0')}:00Z`,
        }));
    }
    const coveringRun = makeRun(399, {
        event: 'schedule',
        display_title: RUN_TITLE_SCHEDULED,
        created_at: '2027-01-02T10:02:00Z',
    });
    const jobPage1 = Array.from({ length: 100 }, (_, i) => ({
        id: 3000 + i,
        name: `Noise job ${i}`,
        status: 'completed',
        conclusion: 'success',
    }));
    const mock = makeMockFetch({
        runPages: [
            { total_count: 101, workflow_runs: page1 },
            { total_count: 101, workflow_runs: [coveringRun] },
        ],
        jobsByRunId: {
            399: {
                pages: [
                    { total_count: 102, jobs: jobPage1 },
                    {
                        total_count: 102,
                        jobs: [
                            { id: 3101, name: PLAN_JOB_NAME, status: 'completed', conclusion: 'success' },
                            { id: 3102, name: REPORT_JOB_NAME, status: 'completed', conclusion: 'success' },
                        ],
                    },
                ],
            },
        },
    });
    const res = await evaluateWorkerDecision(BASE_CONFIG, 'tok', Date.parse('2027-01-02T10:25:00Z'), {
        fetchImpl: mock.fetchImpl,
        retryBaseDelayMs: 0,
    });
    assert.equal(res.action, 'skip');
    assert.equal(res.reason, 'covered_this_hour');
    assert.equal(res.coveringRunId, 399);
});

test('race simulation: late cron, duplicate worker dispatch, cross-hour wait, manual full and delayed previous hour', async () =>
{
    const now1025 = Date.parse('2027-01-02T10:25:00Z');

    // Race 1: Worker dispatches at 10:25:00 (run 301). Late cron arrives at 10:25:02 (run 302)
    // and waits behind 301 until 11:02. When 302 enters guard at 11:02, its targetHour is still 10.
    {
        const run301 = makeRun(301, {
            event: 'workflow_dispatch',
            display_title: RUN_TITLE_HOURLY_DISPATCH,
            status: 'completed',
            conclusion: 'success',
            created_at: '2027-01-02T10:25:00Z',
        });
        const run302 = makeRun(302, {
            event: 'schedule',
            display_title: RUN_TITLE_SCHEDULED,
            status: 'in_progress',
            conclusion: null,
            created_at: '2027-01-02T10:25:02Z',
        });
        const mock = makeMockFetch({
            runs: [run301, run302],
            jobsByRunId: { 301: fullJobs() },
        });
        const guard = await evaluateGuardDecision(BASE_CONFIG, 'tok', 302, {
            fetchImpl: mock.fetchImpl,
            retryBaseDelayMs: 0,
        });
        assert.equal(guard.proceed, false);
        assert.equal(guard.reason, 'covered_this_hour');
        assert.equal(guard.targetHour, '2027-01-02T10');
        assert.equal(guard.coveringRunId, 301);
    }

    // Race 2: Duplicate queued waiter behind self must NOT cause self to skip!
    {
        const run310 = makeRun(310, {
            event: 'schedule',
            display_title: RUN_TITLE_SCHEDULED,
            status: 'in_progress',
            conclusion: null,
            created_at: '2027-01-02T10:11:00Z',
        });
        const run311 = makeRun(311, {
            event: 'workflow_dispatch',
            display_title: RUN_TITLE_HOURLY_DISPATCH,
            status: 'queued',
            conclusion: null,
            created_at: '2027-01-02T10:25:00Z',
        });
        const mock = makeMockFetch({ runs: [run310, run311] });
        const guard = await evaluateGuardDecision(BASE_CONFIG, 'tok', 310, {
            fetchImpl: mock.fetchImpl,
            retryBaseDelayMs: 0,
        });
        assert.equal(guard.proceed, true);
        assert.equal(guard.reason, 'admitted');
        assert.equal(guard.targetHour, '2027-01-02T10');
    }

    // Race 3: Concurrent manual full run is in_progress when schedule enters guard -> schedule skips.
    {
        const manualFull = makeRun(320, {
            event: 'workflow_dispatch',
            display_title: RUN_TITLE_MANUAL_FULL,
            status: 'in_progress',
            conclusion: null,
            created_at: '2027-01-02T10:08:00Z',
        });
        const cronRun = makeRun(321, {
            event: 'schedule',
            display_title: RUN_TITLE_SCHEDULED,
            status: 'in_progress',
            conclusion: null,
            created_at: '2027-01-02T10:11:00Z',
        });
        const mock = makeMockFetch({ runs: [manualFull, cronRun] });
        const guard = await evaluateGuardDecision(BASE_CONFIG, 'tok', 321, {
            fetchImpl: mock.fetchImpl,
            retryBaseDelayMs: 0,
        });
        assert.equal(guard.proceed, false);
        assert.equal(guard.reason, 'other_run_in_progress');
        assert.equal(guard.coveringRunId, 320);
    }

    // Race 4: 09:11 cron delayed to 09:50 finishes at 10:26.
    //   - Worker at 10:25 sees 09:50 in_progress -> skips dispatch.
    //   - 10:11 cron waits behind 09:50 until 10:26; hour 09 does NOT cover hour 10 -> 10:11 proceeds!
    {
        const prevDelayed = makeRun(330, {
            created_at: '2027-01-02T09:50:00Z',
            status: 'in_progress',
            conclusion: null,
        });
        const mockWorker = makeMockFetch({ runs: [prevDelayed] });
        const w = await evaluateWorkerDecision(BASE_CONFIG, 'tok', now1025, {
            fetchImpl: mockWorker.fetchImpl,
            retryBaseDelayMs: 0,
        });
        assert.equal(w.action, 'skip');
        assert.equal(w.reason, 'active_in_progress');

        const prevDone = makeRun(330, {
            created_at: '2027-01-02T09:50:00Z',
            status: 'completed',
            conclusion: 'success',
        });
        const run1011 = makeRun(331, {
            created_at: '2027-01-02T10:11:00Z',
            status: 'in_progress',
            conclusion: null,
        });
        const mockGuard = makeMockFetch({
            runs: [prevDone, run1011],
            jobsByRunId: { 330: fullJobs() },
        });
        const g = await evaluateGuardDecision(BASE_CONFIG, 'tok', 331, {
            fetchImpl: mockGuard.fetchImpl,
            retryBaseDelayMs: 0,
        });
        assert.equal(g.proceed, true);
        assert.equal(g.targetHour, '2027-01-02T10');
    }

    // Race 5: 09:11 cron delayed into hour 10 (created 10:06) succeeded before 10:11 -> 10:11 skips.
    {
        const prevInHour10 = makeRun(340, {
            created_at: '2027-01-02T10:06:00Z',
            status: 'completed',
            conclusion: 'success',
        });
        const run1011 = makeRun(341, {
            created_at: '2027-01-02T10:11:00Z',
            status: 'in_progress',
            conclusion: null,
        });
        const mock = makeMockFetch({
            runs: [prevInHour10, run1011],
            jobsByRunId: { 340: fullJobs() },
        });
        const g = await evaluateGuardDecision(BASE_CONFIG, 'tok', 341, {
            fetchImpl: mock.fetchImpl,
            retryBaseDelayMs: 0,
        });
        assert.equal(g.proceed, false);
        assert.equal(g.reason, 'covered_this_hour');
        assert.equal(g.coveringRunId, 340);
    }

    // Race 6: Previous run failed after duplicate waiter was queued -> waiter proceeds to cover hour 10.
    {
        const failedRun = makeRun(350, {
            created_at: '2027-01-02T10:11:00Z',
            status: 'completed',
            conclusion: 'failure',
        });
        const waiter = makeRun(351, {
            event: 'workflow_dispatch',
            display_title: RUN_TITLE_HOURLY_DISPATCH,
            created_at: '2027-01-02T10:25:00Z',
            status: 'in_progress',
            conclusion: null,
        });
        const mock = makeMockFetch({ runs: [failedRun, waiter] });
        const g = await evaluateGuardDecision(BASE_CONFIG, 'tok', 351, {
            fetchImpl: mock.fetchImpl,
            retryBaseDelayMs: 0,
        });
        assert.equal(g.proceed, true);
        assert.equal(g.reason, 'admitted');
    }
});

test('API failures fail closed, transient 503 recovers, and dispatch POST is never blindly retried', async () =>
{
    const now1025 = Date.parse('2027-01-02T10:25:00Z');

    // Token mint failure -> throws, zero dispatches.
    {
        const mock = makeMockFetch({
            handler: (url) => (url.endsWith('/access_tokens') ? jsonResponse({ message: 'bad creds' }, 401) : null),
        });
        await assert.rejects(() => runScheduledCheck(makeEnv(), now1025, {
            fetchImpl: mock.fetchImpl,
            retryBaseDelayMs: 0,
        }));
        assert.equal(mock.requests.filter((r) => r.url.endsWith('/dispatches')).length, 0);
    }

    // workflow_runs persistent 500 -> retries then fails closed, zero dispatches.
    {
        const mock = makeMockFetch({
            handler: (url) => (url.includes('/actions/workflows/search.yml/runs') ? jsonResponse({ message: 'boom' }, 500) : null),
        });
        await assert.rejects(() => runScheduledCheck(makeEnv(), now1025, {
            fetchImpl: mock.fetchImpl,
            retryBaseDelayMs: 0,
        }));
        assert.equal(mock.requests.filter((r) => r.url.endsWith('/dispatches')).length, 0);
    }

    // workflow_runs transient 503 once -> recovers and dispatches once.
    {
        let first = true;
        const mock = makeMockFetch({
            runs: [],
            handler: (url) =>
            {
                if (first && url.includes('/actions/workflows/search.yml/runs'))
                {
                    first = false;
                    return jsonResponse({ message: 'temporary' }, 503);
                }
                return null;
            },
        });
        const res = await runScheduledCheck(makeEnv(), now1025, {
            fetchImpl: mock.fetchImpl,
            retryBaseDelayMs: 0,
        });
        assert.equal(res.dispatched, true);
        assert.equal(mock.requests.filter((r) => r.url.endsWith('/dispatches')).length, 1);
    }

    // jobs endpoint malformed JSON -> fails closed, zero dispatches.
    {
        const mock = makeMockFetch({
            runs: [makeRun(401, { created_at: '2027-01-02T10:11:00Z' })],
            handler: (url) => (url.endsWith('/runs/401/jobs?per_page=100&page=1')
                ? new Response('{not-json', { status: 200, headers: { 'content-type': 'application/json' } })
                : null),
        });
        await assert.rejects(() => runScheduledCheck(makeEnv(), now1025, {
            fetchImpl: mock.fetchImpl,
            retryBaseDelayMs: 0,
        }));
        assert.equal(mock.requests.filter((r) => r.url.endsWith('/dispatches')).length, 0);
    }

    // Truncated active status listing -> fails closed, zero dispatches.
    {
        const mock = makeMockFetch({
            handler: (url) => (url.includes('status=in_progress')
                ? jsonResponse({ total_count: 150, workflow_runs: [makeRun(402, { status: 'in_progress', conclusion: null })] })
                : null),
        });
        await assert.rejects(() => runScheduledCheck(makeEnv(), now1025, {
            fetchImpl: mock.fetchImpl,
            retryBaseDelayMs: 0,
        }));
        assert.equal(mock.requests.filter((r) => r.url.endsWith('/dispatches')).length, 0);
    }

    // Unfiltered short workflow_runs listing (total_count=2, only current guard returned)
    // must fail closed for BOTH guard (no admission) and worker (no dispatch POST).
    {
        const onlySelf = makeRun(403, {
            event: 'schedule',
            display_title: RUN_TITLE_SCHEDULED,
            status: 'in_progress',
            conclusion: null,
            created_at: '2027-01-02T10:25:00Z',
        });
        const mock = makeMockFetch({
            runs: [onlySelf],
            runPages: [{ total_count: 2, workflow_runs: [onlySelf] }],
        });
        await assert.rejects(
            () => evaluateGuardDecision(BASE_CONFIG, 'tok', 403, {
                fetchImpl: mock.fetchImpl,
                retryBaseDelayMs: 0,
            }),
            /incomplete/,
        );
        await assert.rejects(
            () => runScheduledCheck(makeEnv(), now1025, {
                fetchImpl: mock.fetchImpl,
                retryBaseDelayMs: 0,
            }),
            /incomplete/,
        );
        assert.equal(mock.requests.filter((r) => r.url.endsWith('/dispatches')).length, 0);
    }

    // Duplicate-padded multi-page unfiltered listing (101 total_count, page 2 repeats an ID from page 1)
    // must fail closed because distinct run count is only 100 < 101.
    {
        const page1 = Array.from({ length: 100 }, (_, i) => makeRun(800 - i, {
            event: 'workflow_dispatch',
            display_title: RUN_TITLE_DRY_RUN,
            created_at: '2027-01-02T10:20:00Z',
        }));
        const mock = makeMockFetch({
            runPages: [
                { total_count: 101, workflow_runs: page1 },
                { total_count: 101, workflow_runs: [page1[0]] },
            ],
        });
        await assert.rejects(
            () => runScheduledCheck(makeEnv(), now1025, {
                fetchImpl: mock.fetchImpl,
                retryBaseDelayMs: 0,
            }),
            /incomplete/,
        );
        assert.equal(mock.requests.filter((r) => r.url.endsWith('/dispatches')).length, 0);
    }

    // Short jobs listing (total_count=2, only 1 returned) must fail closed with zero dispatches.
    {
        const coveringCandidate = makeRun(404, { created_at: '2027-01-02T10:11:00Z' });
        const mock = makeMockFetch({
            runs: [coveringCandidate],
            jobsByRunId: {
                404: {
                    pages: [{
                        total_count: 2,
                        jobs: [{ id: 1, name: PLAN_JOB_NAME, status: 'completed', conclusion: 'success' }],
                    }],
                },
            },
        });
        await assert.rejects(
            () => runScheduledCheck(makeEnv(), now1025, {
                fetchImpl: mock.fetchImpl,
                retryBaseDelayMs: 0,
            }),
            /incomplete/,
        );
        assert.equal(mock.requests.filter((r) => r.url.endsWith('/dispatches')).length, 0);
    }

    // Malformed job entries on a full-length page ({total_count: 2, jobs: [plan, null]})
    // must fail closed for BOTH guard (no admission) and worker (zero dispatch POSTs).
    {
        const malformedCases = [
            [
                { id: 1, name: PLAN_JOB_NAME, status: 'completed', conclusion: 'success' },
                null,
            ],
            [
                { id: 1, name: PLAN_JOB_NAME, status: 'completed', conclusion: 'success' },
                { name: REPORT_JOB_NAME, status: 'completed', conclusion: 'success' },
            ],
            [
                { id: 1, name: PLAN_JOB_NAME, status: 'completed', conclusion: 'success' },
                { id: 2, name: '', status: 'completed', conclusion: 'success' },
            ],
            [
                { id: 1, name: PLAN_JOB_NAME, status: 'completed', conclusion: 'success' },
                { id: 2, name: REPORT_JOB_NAME, status: 'completed', conclusion: null },
            ],
        ];
        for (const jobs of malformedCases)
        {
            const coveringCandidate = makeRun(405, { created_at: '2027-01-02T10:11:00Z' });
            const selfGuard = makeRun(406, {
                event: 'schedule',
                display_title: RUN_TITLE_SCHEDULED,
                status: 'in_progress',
                conclusion: null,
                created_at: '2027-01-02T10:25:00Z',
            });
            const mockGuard = makeMockFetch({
                runs: [coveringCandidate, selfGuard],
                jobsByRunId: {
                    405: { pages: [{ total_count: 2, jobs }] },
                },
            });
            await assert.rejects(
                () => evaluateGuardDecision(BASE_CONFIG, 'tok', 406, {
                    fetchImpl: mockGuard.fetchImpl,
                    retryBaseDelayMs: 0,
                }),
                /Malformed job|missing/,
            );
            const mockWorker = makeMockFetch({
                runs: [coveringCandidate],
                jobsByRunId: {
                    405: { pages: [{ total_count: 2, jobs }] },
                },
            });
            await assert.rejects(
                () => runScheduledCheck(makeEnv(), now1025, {
                    fetchImpl: mockWorker.fetchImpl,
                    retryBaseDelayMs: 0,
                }),
                /Malformed job|missing/,
            );
            assert.equal(mockWorker.requests.filter((r) => r.url.endsWith('/dispatches')).length, 0);
        }
    }

    // Duplicate-padded multi-page jobs listing (101 total_count, page 2 repeats job id from page 1)
    // must fail closed with zero dispatches.
    {
        const coveringCandidate = makeRun(407, { created_at: '2027-01-02T10:11:00Z' });
        const jobPage1 = Array.from({ length: 100 }, (_, i) => ({
            id: 5000 + i,
            name: `Noise job ${i}`,
            status: 'completed',
            conclusion: 'success',
        }));
        const mock = makeMockFetch({
            runs: [coveringCandidate],
            jobsByRunId: {
                407: {
                    pages: [
                        { total_count: 101, jobs: jobPage1 },
                        { total_count: 101, jobs: [jobPage1[0]] },
                    ],
                },
            },
        });
        await assert.rejects(
            () => runScheduledCheck(makeEnv(), now1025, {
                fetchImpl: mock.fetchImpl,
                retryBaseDelayMs: 0,
            }),
            /incomplete/,
        );
        assert.equal(mock.requests.filter((r) => r.url.endsWith('/dispatches')).length, 0);
    }

    // Dispatch POST 500 -> throws and sends exactly ONE POST (no blind retry).
    {
        const mock = makeMockFetch({ runs: [], dispatchStatus: 500 });
        await assert.rejects(() => runScheduledCheck(makeEnv(), now1025, {
            fetchImpl: mock.fetchImpl,
            retryBaseDelayMs: 0,
        }));
        assert.equal(mock.requests.filter((r) => r.url.endsWith('/dispatches')).length, 1);
    }
});

test('worker fetch handler exposes no trigger endpoint', async () =>
{
    const res = await worker.fetch(new Request('https://example.invalid/', { method: 'POST' }));
    assert.equal(res.status, 404);
});

test('guard.mjs CLI works end-to-end against a loopback HTTP server and fails closed on API error', async () =>
{
    const mode = { value: 'skip' };
    const server = http.createServer((req, res) =>
    {
        const parsed = new URL(req.url || '/', 'http://127.0.0.1');
        res.setHeader('content-type', 'application/json');
        if (mode.value === 'error')
        {
            res.statusCode = 500;
            res.end(JSON.stringify({ message: 'outage' }));
            return;
        }
        if (parsed.pathname === '/repos/buster14a/buster/actions/runs/902')
        {
            res.end(JSON.stringify(makeRun(902, {
                event: 'schedule',
                display_title: RUN_TITLE_SCHEDULED,
                status: 'in_progress',
                conclusion: null,
                created_at: '2027-01-02T10:25:02Z',
            })));
            return;
        }
        if (parsed.pathname === '/repos/buster14a/buster/actions/workflows/search.yml/runs')
        {
            const statusFilter = parsed.searchParams.get('status');
            const runs = mode.value === 'skip'
                ? [
                    makeRun(901, {
                        event: 'workflow_dispatch',
                        display_title: RUN_TITLE_HOURLY_DISPATCH,
                        status: 'completed',
                        conclusion: 'success',
                        created_at: '2027-01-02T10:25:00Z',
                    }),
                    makeRun(902, {
                        event: 'schedule',
                        display_title: RUN_TITLE_SCHEDULED,
                        status: 'in_progress',
                        conclusion: null,
                        created_at: '2027-01-02T10:25:02Z',
                    }),
                ]
                : [
                    makeRun(902, {
                        event: 'schedule',
                        display_title: RUN_TITLE_SCHEDULED,
                        status: 'in_progress',
                        conclusion: null,
                        created_at: '2027-01-02T10:25:02Z',
                    }),
                ];
            const filtered = statusFilter ? runs.filter((r) => r.status === statusFilter) : runs;
            res.end(JSON.stringify({ total_count: filtered.length, workflow_runs: filtered }));
            return;
        }
        if (parsed.pathname === '/repos/buster14a/buster/actions/runs/901/jobs')
        {
            const jobs = fullJobs();
            res.end(JSON.stringify({ total_count: jobs.length, jobs }));
            return;
        }
        res.statusCode = 404;
        res.end(JSON.stringify({ message: 'not found' }));
    });

    await new Promise((resolve) => server.listen(0, '127.0.0.1', resolve));
    const addr = server.address();
    const apiBase = `http://127.0.0.1:${addr.port}`;
    const dir = mkdtempSync(join(tmpdir(), 'search-guard-test-'));
    const guardScript = new URL('../../../buster/tools/ci/search-scheduler/guard.mjs', import.meta.url).pathname;

    try
    {
        const outSkip = join(dir, 'skip.out');
        const sumSkip = join(dir, 'skip.md');
        await execFileAsync(process.execPath, [guardScript], {
            env: {
                ...process.env,
                GH_TOKEN: 'mock',
                GITHUB_REPOSITORY: 'buster14a/buster',
                GITHUB_WORKFLOW_FILE: 'search.yml',
                GITHUB_API_BASE: apiBase,
                GITHUB_RUN_ID: '902',
                GITHUB_OUTPUT: outSkip,
                GITHUB_STEP_SUMMARY: sumSkip,
            },
        });
        assert.match(readFileSync(outSkip, 'utf8'), /^proceed=false$/m);
        assert.match(readFileSync(outSkip, 'utf8'), /^reason=covered_this_hour$/m);
        assert.match(readFileSync(outSkip, 'utf8'), /^covering_run_id=901$/m);
        assert.match(readFileSync(sumSkip, 'utf8'), /skipped duplicate run 902/);

        mode.value = 'admit';
        const outAdmit = join(dir, 'admit.out');
        await execFileAsync(process.execPath, [guardScript], {
            env: {
                ...process.env,
                GH_TOKEN: 'mock',
                GITHUB_REPOSITORY: 'buster14a/buster',
                GITHUB_WORKFLOW_FILE: 'search.yml',
                GITHUB_API_BASE: apiBase,
                GITHUB_RUN_ID: '902',
                GITHUB_OUTPUT: outAdmit,
            },
        });
        assert.match(readFileSync(outAdmit, 'utf8'), /^proceed=true$/m);
        assert.match(readFileSync(outAdmit, 'utf8'), /^reason=admitted$/m);

        mode.value = 'error';
        await assert.rejects(
            () => execFileAsync(process.execPath, [guardScript], {
                env: {
                    ...process.env,
                    GH_TOKEN: 'mock',
                    GITHUB_REPOSITORY: 'buster14a/buster',
                    GITHUB_WORKFLOW_FILE: 'search.yml',
                    GITHUB_API_BASE: apiBase,
                    GITHUB_RUN_ID: '902',
                },
            }),
            /FAIL closed/,
        );
    }
    finally
    {
        rmSync(dir, { recursive: true, force: true });
        await new Promise((resolve) => server.close(resolve));
    }
});

function parseSearchWorkflowJobs(yamlText)
{
    const jobsStart = yamlText.indexOf('\njobs:\n');
    assert.ok(jobsStart >= 0, 'search.yml must define jobs:');
    const lines = yamlText.slice(jobsStart + 7).split('\n');
    const jobs = {};
    let current = null;
    for (let i = 0; i < lines.length; i += 1)
    {
        const line = lines[i];
        const jobMatch = line.match(/^  ([a-z]+):$/);
        if (jobMatch)
        {
            current = { name: jobMatch[1], needs: [], ifExpr: null, steps: {} };
            jobs[current.name] = current;
            continue;
        }
        if (!current)
        {
            continue;
        }
        const needsInline = line.match(/^    needs: (.+)$/);
        if (needsInline)
        {
            const raw = needsInline[1].trim();
            if (raw.startsWith('[') && raw.endsWith(']'))
            {
                current.needs = raw.slice(1, -1).split(',').map((s) => s.trim()).filter(Boolean);
            }
            else
            {
                current.needs = [raw];
            }
            continue;
        }
        const ifMatch = line.match(/^    if: (.+)$/);
        if (ifMatch)
        {
            let expr = ifMatch[1].trim();
            if (expr === '>-')
            {
                const parts = [];
                while (i + 1 < lines.length && /^      /.test(lines[i + 1]))
                {
                    i += 1;
                    parts.push(lines[i].trim());
                }
                expr = parts.join(' ');
            }
            current.ifExpr = expr;
        }
    }
    return jobs;
}

function evalGhaExpr(expr, ctx)
{
    // Normalize GitHub Actions helpers/contexts to a small pure evaluator for search.yml expressions.
    const jsExpr = expr
        .replaceAll('!cancelled()', 'true')
        .replaceAll('always()', 'true')
        .replace(/endsWith\(([^,]+),\s*([^)]+)\)/g, 'String($1).toLowerCase().endsWith(String($2).toLowerCase())');
    const fn = new Function('github', 'inputs', 'needs', `return Boolean(${jsExpr});`);
    return fn(ctx.github, ctx.inputs, ctx.needs);
}

function hasSkippedAncestor(jobName, jobs, results, visited = new Set())
{
    if (visited.has(jobName))
    {
        return false;
    }
    visited.add(jobName);
    for (const dep of jobs[jobName].needs)
    {
        if (results[dep] === 'skipped' || hasSkippedAncestor(dep, jobs, results, visited))
        {
            return true;
        }
    }
    return false;
}

function hasFailedAncestor(jobName, jobs, results, visited = new Set())
{
    if (visited.has(jobName))
    {
        return false;
    }
    visited.add(jobName);
    for (const dep of jobs[jobName].needs)
    {
        if (results[dep] === 'failure' || hasFailedAncestor(dep, jobs, results, visited))
        {
            return true;
        }
    }
    return false;
}

function simulateWorkflow(yamlText, { github, inputs, guardEnforcedOutcome = 'admitted' })
{
    const jobs = parseSearchWorkflowJobs(yamlText);
    const enforceMatch = yamlText.match(/SEARCH_GUARD_ENFORCE: >-\n\s+\$\{\{([\s\S]*?)\}\}/);
    assert.ok(enforceMatch, 'guard step must define SEARCH_GUARD_ENFORCE');
    const enforceExpr = enforceMatch[1].replace(/\s+/g, ' ').trim();
    const enforceGuard = evalGhaExpr(enforceExpr.replace(/&& '1' \|\| '0'$/, ''), { github, inputs, needs: {} });

    const order = ['guard', 'test', 'plan', 'prepare', 'search', 'report'];
    const results = {};
    const outputs = {};
    const needsCtx = {};

    for (const name of order)
    {
        const job = jobs[name];
        assert.ok(job, `missing job ${name}`);
        let shouldRun;
        if (!job.ifExpr)
        {
            shouldRun = !hasFailedAncestor(name, jobs, results) && !hasSkippedAncestor(name, jobs, results);
        }
        else if (job.ifExpr.includes('!cancelled()') || job.ifExpr.includes('always()'))
        {
            shouldRun = evalGhaExpr(job.ifExpr, { github, inputs, needs: needsCtx });
        }
        else
        {
            // Implicit success() in GitHub Actions skips when any ancestor failed or was skipped (actions/runner#2205).
            shouldRun = !hasFailedAncestor(name, jobs, results)
                && !hasSkippedAncestor(name, jobs, results)
                && evalGhaExpr(job.ifExpr, { github, inputs, needs: needsCtx });
        }

        if (!shouldRun)
        {
            results[name] = 'skipped';
            outputs[name] = {};
        }
        else if (name === 'guard')
        {
            if (!enforceGuard)
            {
                results.guard = 'success';
                outputs.guard = { proceed: 'true', reason: 'manual_bypass' };
            }
            else if (guardEnforcedOutcome === 'admitted')
            {
                results.guard = 'success';
                outputs.guard = { proceed: 'true', reason: 'admitted' };
            }
            else if (guardEnforcedOutcome === 'duplicate')
            {
                results.guard = 'success';
                outputs.guard = { proceed: 'false', reason: 'covered_this_hour' };
            }
            else
            {
                results.guard = 'failure';
                outputs.guard = {};
            }
        }
        else
        {
            results[name] = 'success';
            outputs[name] = {};
        }
        needsCtx[name] = { result: results[name], outputs: outputs[name] };
    }
    return { results, outputs, enforceGuard };
}

test('workflow dependency outcomes preserve manual replays, dry runs, PR fixtures, duplicate skips and failed guards', () =>
{
    const workflow = readFileSync(new URL('../../../../.github/workflows/search.yml', import.meta.url), 'utf8');
    const wrangler = readFileSync(new URL('../../../buster/tools/ci/search-scheduler/wrangler.toml', import.meta.url), 'utf8');

    assert.match(workflow, /cron: '11 \* \* \* \*'/);
    assert.match(workflow, /run-name:/);
    assert.match(workflow, /'hosted-search-hourly-main'/);
    assert.match(workflow, /hosted-search-manual-\{0\}/);
    assert.match(workflow, /hosted-search-dry-\{0\}/);
    assert.match(workflow, /hosted-search-pr-\{0\}/);
    assert.match(workflow, /hosted-search-ref-\{0\}/);
    assert.match(workflow, /node src\/buster\/tools\/ci\/search-scheduler\/guard\.mjs/);
    assert.match(workflow, /node --test src\/tests\/tools\/ci\/search-scheduler\.test\.mjs/);
    assert.match(wrangler, /crons = \["25 \* \* \* \*"\]/);
    assert.match(wrangler, /workers_dev = false/);
    assert.doesNotMatch(wrangler, /PRIVATE_KEY\s*=/);
    const compatMatch = wrangler.match(/^compatibility_date\s*=\s*"(\d{4}-\d{2}-\d{2})"/m);
    assert.ok(compatMatch, 'wrangler.toml must declare compatibility_date');
    assert.ok(
        compatMatch[1] >= '2026-12-22' || /compatibility_flags\s*=\s*\[[^\]]*"fetch_redirect_error"/.test(wrangler),
        'wrangler.toml must enable fetch redirect: "error" support (compatibility_date >= 2026-12-22 or fetch_redirect_error)',
    );

    const defaults = { budget: '1800', guaranteed: '2', spare: '6', seed: '', dry_run: false };
    const mainRepo = { repository_id: '1421805693', ref: 'refs/heads/main', actor: 'davidgmbb' };

    // 1. Seeded manual replay on main MUST bypass guard with success and run plan/prepare/search/report.
    const seeded = simulateWorkflow(workflow, {
        github: { ...mainRepo, event_name: 'workflow_dispatch' },
        inputs: { ...defaults, seed: '5715' },
        guardEnforcedOutcome: 'duplicate',
    });
    assert.equal(seeded.enforceGuard, false);
    assert.equal(seeded.outputs.guard.proceed, 'true');
    assert.equal(seeded.outputs.guard.reason, 'manual_bypass');
    assert.deepEqual(seeded.results, {
        guard: 'success',
        test: 'success',
        plan: 'success',
        prepare: 'success',
        search: 'success',
        report: 'success',
    });

    // 2. Dry run on main MUST bypass guard with success and run all jobs.
    const dry = simulateWorkflow(workflow, {
        github: { ...mainRepo, event_name: 'workflow_dispatch' },
        inputs: { ...defaults, dry_run: true },
        guardEnforcedOutcome: 'duplicate',
    });
    assert.equal(dry.enforceGuard, false);
    assert.deepEqual(dry.results, seeded.results);

    // 3. Human default dispatch on main MUST bypass guard with success and run all jobs.
    const humanDefault = simulateWorkflow(workflow, {
        github: { ...mainRepo, event_name: 'workflow_dispatch', actor: 'davidgmbb' },
        inputs: defaults,
        guardEnforcedOutcome: 'duplicate',
    });
    assert.equal(humanDefault.enforceGuard, false);
    assert.deepEqual(humanDefault.results, seeded.results);

    // 4. PR fixture MUST skip guard and plan/prepare/search/report, running only test.
    const pr = simulateWorkflow(workflow, {
        github: { ...mainRepo, event_name: 'pull_request', ref: 'refs/pull/1/merge' },
        inputs: {},
    });
    assert.deepEqual(pr.results, {
        guard: 'skipped',
        test: 'success',
        plan: 'skipped',
        prepare: 'skipped',
        search: 'skipped',
        report: 'skipped',
    });

    // 5. Automated schedule duplicate MUST enforce guard and skip test/plan/prepare/search/report.
    const dup = simulateWorkflow(workflow, {
        github: { ...mainRepo, event_name: 'schedule' },
        inputs: {},
        guardEnforcedOutcome: 'duplicate',
    });
    assert.equal(dup.enforceGuard, true);
    assert.equal(dup.outputs.guard.proceed, 'false');
    assert.deepEqual(dup.results, {
        guard: 'success',
        test: 'skipped',
        plan: 'skipped',
        prepare: 'skipped',
        search: 'skipped',
        report: 'skipped',
    });

    // 6. Automated bot default dispatch admitted MUST run all jobs.
    const botAdmitted = simulateWorkflow(workflow, {
        github: { ...mainRepo, event_name: 'workflow_dispatch', actor: 'buster-search-scheduler[bot]' },
        inputs: defaults,
        guardEnforcedOutcome: 'admitted',
    });
    assert.equal(botAdmitted.enforceGuard, true);
    assert.deepEqual(botAdmitted.results, seeded.results);

    // 7. Failed guard MUST fail closed and skip test/plan/prepare/search/report.
    const failedGuard = simulateWorkflow(workflow, {
        github: { ...mainRepo, event_name: 'schedule' },
        inputs: {},
        guardEnforcedOutcome: 'failure',
    });
    assert.equal(failedGuard.enforceGuard, true);
    assert.deepEqual(failedGuard.results, {
        guard: 'failure',
        test: 'skipped',
        plan: 'skipped',
        prepare: 'skipped',
        search: 'skipped',
        report: 'skipped',
    });
});
