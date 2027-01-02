// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2027 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Free-tier Cloudflare Worker for hourly search.yml fallback scheduling (#5715, G1).
// Runs on cron `25 * * * *` (UTC). Uses a repo-only GitHub App authenticated via
// Worker secrets (GITHUB_APP_ID, GITHUB_APP_INSTALLATION_ID, GITHUB_APP_PRIVATE_KEY)
// and dispatches search.yml on main with defaults only when no full search is queued,
// running, or already covered for the current UTC hour.
//
// Zero external dependencies; exposes no HTTP trigger route (fetch returns 404).

import {
    DEFAULT_CONFIG,
    SchedulerError,
    dispatchDefaultSearch,
    evaluateWorkerDecision,
    normalizeApiBase,
    parseRepository,
} from './policy.mjs';

const PKCS8_RSA_HEADER = new Uint8Array([
    0x30, 0x0d,
    0x06, 0x09, 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, 0x01,
    0x05, 0x00,
]);

function base64UrlEncodeBytes(bytes)
{
    let binary = '';
    for (let i = 0; i < bytes.length; i += 1)
    {
        binary += String.fromCharCode(bytes[i]);
    }
    return btoa(binary).replace(/\+/g, '-').replace(/\//g, '_').replace(/=+$/g, '');
}

function base64UrlEncodeJson(value)
{
    const encoded = new TextEncoder().encode(JSON.stringify(value));
    return base64UrlEncodeBytes(encoded);
}

function derEncodeLength(length)
{
    if (length < 0x80)
    {
        return new Uint8Array([length]);
    }
    const bytes = [];
    let remaining = length;
    while (remaining > 0)
    {
        bytes.unshift(remaining & 0xff);
        remaining >>>= 8;
    }
    return new Uint8Array([0x80 | bytes.length, ...bytes]);
}

function derTag(tag, content)
{
    const len = derEncodeLength(content.length);
    const out = new Uint8Array(1 + len.length + content.length);
    out[0] = tag;
    out.set(len, 1);
    out.set(content, 1 + len.length);
    return out;
}

function concatBytes(parts)
{
    let total = 0;
    for (const part of parts)
    {
        total += part.length;
    }
    const out = new Uint8Array(total);
    let offset = 0;
    for (const part of parts)
    {
        out.set(part, offset);
        offset += part.length;
    }
    return out;
}

/**
 * Wrap a PKCS#1 RSAPrivateKey DER buffer into a PKCS#8 PrivateKeyInfo DER buffer
 * so Web Crypto's importKey('pkcs8', ...) accepts keys downloaded directly from GitHub.
 */
export function wrapPkcs1InPkcs8(pkcs1Bytes)
{
    const version = new Uint8Array([0x02, 0x01, 0x00]);
    const privateKeyOctet = derTag(0x04, pkcs1Bytes);
    return derTag(0x30, concatBytes([version, PKCS8_RSA_HEADER, privateKeyOctet]));
}

export function decodePemPrivateKey(rawPem)
{
    if (typeof rawPem !== 'string' || !rawPem.trim())
    {
        throw new SchedulerError('Missing GITHUB_APP_PRIVATE_KEY secret');
    }
    const normalized = rawPem.replace(/\\n/g, '\n').trim();
    const isPkcs8 = normalized.includes('-----BEGIN PRIVATE KEY-----');
    const isPkcs1 = normalized.includes('-----BEGIN RSA PRIVATE KEY-----');
    if (!isPkcs8 && !isPkcs1)
    {
        throw new SchedulerError('GITHUB_APP_PRIVATE_KEY must be a PEM PKCS#1 or PKCS#8 RSA private key');
    }
    const body = normalized
        .replace(/-----BEGIN (RSA )?PRIVATE KEY-----/g, '')
        .replace(/-----END (RSA )?PRIVATE KEY-----/g, '')
        .replace(/\s+/g, '');
    if (!body)
    {
        throw new SchedulerError('GITHUB_APP_PRIVATE_KEY body is empty');
    }
    let binary;
    try
    {
        binary = atob(body);
    }
    catch
    {
        throw new SchedulerError('GITHUB_APP_PRIVATE_KEY is not valid base64');
    }
    const bytes = new Uint8Array(binary.length);
    for (let i = 0; i < binary.length; i += 1)
    {
        bytes[i] = binary.charCodeAt(i);
    }
    return isPkcs1 ? wrapPkcs1InPkcs8(bytes) : bytes;
}

export async function createGitHubAppJwt(appId, privateKeyPem, nowMs = Date.now(), subtle = crypto.subtle)
{
    const issuer = String(appId || '').trim();
    if (!/^\d+$/.test(issuer))
    {
        throw new SchedulerError('GITHUB_APP_ID must be a numeric string');
    }
    const pkcs8 = decodePemPrivateKey(privateKeyPem);
    const key = await subtle.importKey(
        'pkcs8',
        pkcs8,
        { name: 'RSASSA-PKCS1-v1_5', hash: 'SHA-256' },
        false,
        ['sign'],
    );
    const nowSec = Math.floor(nowMs / 1000);
    const header = base64UrlEncodeJson({ alg: 'RS256', typ: 'JWT' });
    const payload = base64UrlEncodeJson({
        iss: issuer,
        iat: nowSec - 60,
        exp: nowSec + 540,
    });
    const signingInput = `${header}.${payload}`;
    const signature = await subtle.sign(
        'RSASSA-PKCS1-v1_5',
        key,
        new TextEncoder().encode(signingInput),
    );
    return `${signingInput}.${base64UrlEncodeBytes(new Uint8Array(signature))}`;
}

export async function mintInstallationToken(config, appJwt, options = {})
{
    const fetchImpl = options.fetchImpl || fetch;
    const timeoutMs = options.requestTimeoutMs ?? DEFAULT_CONFIG.requestTimeoutMs;
    const installationId = String(config.installationId || '').trim();
    if (!/^\d+$/.test(installationId))
    {
        throw new SchedulerError('GITHUB_APP_INSTALLATION_ID must be a numeric string');
    }
    const apiBase = normalizeApiBase(config.apiBase);
    const { repo } = parseRepository(config.repository);
    const url = `${apiBase}/app/installations/${installationId}/access_tokens`;

    const signal = (typeof AbortSignal !== 'undefined' && typeof AbortSignal.timeout === 'function')
        ? AbortSignal.timeout(timeoutMs)
        : undefined;

    const response = await fetchImpl(url, {
        method: 'POST',
        headers: {
            Accept: 'application/vnd.github+json',
            Authorization: `Bearer ${appJwt}`,
            'Content-Type': 'application/json',
            'User-Agent': 'buster-search-scheduler',
            'X-GitHub-Api-Version': '2022-11-28',
        },
        // Explicitly downscope the installation token to this single repository and actions:write.
        body: JSON.stringify({
            repositories: [repo],
            permissions: {
                actions: 'write',
            },
        }),
        redirect: 'error',
        signal,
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
        throw new SchedulerError(`Failed to mint installation token: HTTP ${response.status}${detail}`, response.status);
    }

    let data;
    try
    {
        data = await response.json();
    }
    catch (err)
    {
        throw new SchedulerError(`Installation token response was invalid JSON: ${err?.message || String(err)}`, response.status);
    }

    if (!data || typeof data.token !== 'string' || !data.token)
    {
        throw new SchedulerError('Installation token response missing token');
    }
    return data.token;
}

export function readWorkerConfig(env)
{
    if (!env || typeof env !== 'object')
    {
        throw new SchedulerError('Worker env is missing');
    }
    const config = {
        repository: env.GITHUB_REPOSITORY || DEFAULT_CONFIG.repository,
        workflowFile: env.GITHUB_WORKFLOW_FILE || DEFAULT_CONFIG.workflowFile,
        ref: env.GITHUB_REF || DEFAULT_CONFIG.ref,
        apiBase: normalizeApiBase(env.GITHUB_API_BASE || DEFAULT_CONFIG.apiBase),
        appId: env.GITHUB_APP_ID,
        installationId: env.GITHUB_APP_INSTALLATION_ID,
        privateKeyPem: env.GITHUB_APP_PRIVATE_KEY,
        perPage: DEFAULT_CONFIG.perPage,
        maxRunPages: DEFAULT_CONFIG.maxRunPages,
        maxJobPages: DEFAULT_CONFIG.maxJobPages,
        requestTimeoutMs: DEFAULT_CONFIG.requestTimeoutMs,
        retryCount: DEFAULT_CONFIG.retryCount,
        retryBaseDelayMs: DEFAULT_CONFIG.retryBaseDelayMs,
    };
    parseRepository(config.repository);
    if (!/^\d+$/.test(String(config.appId || '').trim()))
    {
        throw new SchedulerError('GITHUB_APP_ID must be a numeric string');
    }
    if (!/^\d+$/.test(String(config.installationId || '').trim()))
    {
        throw new SchedulerError('GITHUB_APP_INSTALLATION_ID must be a numeric string');
    }
    if (typeof config.privateKeyPem !== 'string' || !config.privateKeyPem.trim())
    {
        throw new SchedulerError('Missing GITHUB_APP_PRIVATE_KEY secret');
    }
    return config;
}

export async function runScheduledCheck(env, nowMs = Date.now(), options = {})
{
    const config = readWorkerConfig(env);
    const appJwt = await createGitHubAppJwt(config.appId, config.privateKeyPem, nowMs, options.subtle);
    const token = await mintInstallationToken(config, appJwt, options);
    const decision = await evaluateWorkerDecision(config, token, nowMs, options);
    if (decision.action !== 'dispatch')
    {
        return {
            ...decision,
            dispatched: false,
        };
    }
    const dispatchResult = await dispatchDefaultSearch(config, token, options);
    return {
        ...decision,
        dispatched: dispatchResult.dispatched,
        dispatchStatus: dispatchResult.status,
    };
}

export default {
    async scheduled(controller, env, ctx)
    {
        const scheduledTime = typeof controller?.scheduledTime === 'number'
            ? controller.scheduledTime
            : Date.now();
        const task = runScheduledCheck(env, scheduledTime).then((result) =>
        {
            console.log(JSON.stringify({
                component: 'buster-search-scheduler',
                ...result,
            }));
            return result;
        });
        if (ctx && typeof ctx.waitUntil === 'function')
        {
            ctx.waitUntil(task);
        }
        return task;
    },

    async fetch()
    {
        return new Response('Not Found\n', {
            status: 404,
            headers: { 'content-type': 'text/plain; charset=utf-8' },
        });
    },
};
