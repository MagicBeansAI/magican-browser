// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

import { execFile } from 'node:child_process';
import { resolve } from 'node:path';
import { setTimeout as sleep } from 'node:timers/promises';

const CDP = 'http://127.0.0.1:9333';
const ENGINE = 'http://127.0.0.1:3002';
const LIMIT_MS = 2_000;
const EAR_PATH = '/everyday-magic/ear';
const EAR_STATES = new Set([
	'ready', 'connecting', 'browser-off', 'identity-pending', 'settings-pending',
	'settings-unconfirmed', 'origin-changed', 'stream-pending', 'authority-changed', 'scope-unverified'
]);

const usage = [
	'Usage: walk-checks.sh [--fixture-profile] [--watch-restart] [--smoke-bin PATH] [--confirm-no-strip]',
	'  --fixture-profile   Inspect only an isolated fixture browser listening on 127.0.0.1:9333.',
	'  --watch-restart     Wait up to 60 seconds for C1 to restart the engine. Requires --fixture-profile.',
	'  --smoke-bin PATH    Run the signed browser-smoke binary before attaching CDP. Close other clients first.',
	'  --confirm-no-strip  Record an operator-confirmed absence of Chrome automation UI on a visible signed lane.',
	'',
	'The script sends no chat messages, changes no settings, and restarts no services.',
	'For Go send, use a disposable profile/workspace, select New conversation, and send a synthetic',
	'marker only to Desktop chat. Verify the reply, then use Delete session on that fixture thread only.',
	'Exit 1 for a failed check, 2 for invalid options, and 0 when all checks are PASS or MANUAL.'
].join('\n');

function parseOptions(args) {
	const options = { fixture: false, watchRestart: false, smokeBin: null, noStrip: false };
	for (let i = 0; i < args.length; i += 1) {
		switch (args[i]) {
			case '--fixture-profile': options.fixture = true; break;
			case '--watch-restart': options.watchRestart = true; break;
			case '--confirm-no-strip': options.noStrip = true; break;
			case '--smoke-bin': {
				const path = args[++i];
				if (!path || path.startsWith('-')) return null;
				options.smokeBin = resolve(path);
				break;
			}
			default: return null;
		}
	}
	if ((options.watchRestart && !options.fixture) || (options.noStrip && !options.smokeBin)) return null;
	return options;
}

async function get(url) {
	try {
		return await fetch(url, { redirect: 'error', signal: AbortSignal.timeout(LIMIT_MS) });
	} catch {
		return null;
	}
}

async function readJson(url) {
	const response = await get(url);
	if (!response?.ok) return null;
	try {
		return await response.json();
	} catch {
		return null;
	}
}

async function readStartup() {
	const data = await readJson(ENGINE + '/api/magician/v2/startup');
	if (typeof data?.bootId !== 'string' || !/^[a-zA-Z0-9_-]{1,128}$/.test(data.bootId)) return null;
	return { bootId: data.bootId, api: data.capabilities?.api === true };
}

async function findTargets() {
	const rows = await readJson(CDP + '/json/list');
	if (!Array.isArray(rows)) return [];
	return rows.flatMap(row => {
		if (typeof row?.id !== 'string' || !/^[a-zA-Z0-9_-]{1,128}$/.test(row.id)) return [];
		try {
			const page = new URL(row.url);
			const socket = new URL(row.webSocketDebuggerUrl);
			if (page.protocol !== 'chrome-untrusted:' || page.hostname !== 'magican-app' ||
				page.username || page.password || page.port) return [];
			if (socket.origin !== 'ws://127.0.0.1:9333' || socket.username || socket.password ||
				socket.pathname !== '/devtools/page/' + row.id || socket.search || socket.hash) return [];
			return [{
				path: page.pathname.replace(/\/$/, ''),
				newDesktop: page.searchParams.get('new-desktop') === '1' && page.hash === '#import-browser',
				socket: socket.href
			}];
		} catch {
			return [];
		}
	});
}

function uniqueTarget(targets, ...paths) {
	const matches = targets.filter(target => paths.includes(target.path));
	return matches.length === 1 ? matches[0] : null;
}

// Evaluate only the constant observations below. Never enable Network or export
// headers, storage, DOM text, target titles, or arbitrary evaluation results.
function observePage(target, expression) {
	if (!target) return Promise.resolve(null);
	const guarded = "location.protocol === 'chrome-untrusted:' && location.host === 'magican-app' && " +
		"location.pathname.replace(/\\/$/, '') === " + JSON.stringify(target.path) + ' ? (' + expression + ') : null';
	return new Promise(done => {
		let socket;
		try {
			socket = new WebSocket(target.socket);
		} catch {
			done(null);
			return;
		}
		const timer = setTimeout(() => finish(null), LIMIT_MS);
		function finish(value) {
			clearTimeout(timer);
			if (socket.readyState < WebSocket.CLOSING) socket.close();
			done(value);
		}
		socket.addEventListener('open', () => {
			try {
				socket.send(JSON.stringify({
					id: 1, method: 'Runtime.evaluate', params: { expression: guarded, returnByValue: true }
				}));
			} catch {
				finish(null);
			}
		}, { once: true });
		socket.addEventListener('error', () => finish(null), { once: true });
		socket.addEventListener('close', () => finish(null), { once: true });
		socket.addEventListener('message', event => {
			try {
				const reply = JSON.parse(event.data);
				if (reply.id === 1) {
					finish(reply.result?.exceptionDetails ? null : reply.result?.result?.value ?? null);
				}
			} catch {
				finish(null);
			}
		});
	});
}

const EAR_OBSERVATION = "document.documentElement.dataset.emCaptureStatus";
const HOME_OBSERVATION = "Boolean(document.querySelector('[aria-label=\"Startup requests\"]'))";
const TAPE_OBSERVATION = "({ scrubber: Boolean(document.querySelector('[aria-label=\"Scrub browser observations\"]')), frame: Boolean(document.querySelector('img[alt=\"Recorded browser viewport\"]')?.naturalWidth) })";
const STAR_OBSERVATION = "Boolean(document.querySelector('[aria-label=\"Wave to the Magican star\"]'))";
const COMPOSER_OBSERVATION = "Boolean(document.querySelector('[aria-label=\"Message\"]'))";

async function earState(target) {
	const state = await observePage(target, EAR_OBSERVATION);
	return EAR_STATES.has(state) ? state : null;
}

async function checkEar(target, startup, watchRestart) {
	const initial = await earState(target);
	const evidence = 'startup API=' + (startup ? (startup.api ? 'ready' : 'warming') + ' boot=' + startup.bootId : 'unavailable') +
		'; Ear=' + (initial ?? 'unobserved');
	if (!watchRestart || !startup?.api || initial !== 'ready') {
		return ['MANUAL', evidence + '; open the fixture Ear and use --watch-restart to verify recovery'];
	}

	console.error('Ear is ready. C1 can restart the engine now. Observing the same Ear for up to 60 seconds.');
	const deadline = Date.now() + 60_000;
	let newBoot = null;
	let lostState = null;
	let lastState = initial;
	while (Date.now() < deadline) {
		await sleep(500);
		const [current, state] = await Promise.all([readStartup(), earState(target)]);
		lastState = state;
		if (!current || !current.api || current.bootId !== startup.bootId) {
			if (state && state !== 'ready') lostState = state;
		}
		if (!current?.api || current.bootId === startup.bootId) continue;
		newBoot = current.bootId;
		if (state === 'ready' && lostState) {
			return ['PASS', 'Ear ready → ' + lostState + ' → ready; engine boot ' + startup.bootId + ' → ' + newBoot];
		}
	}
	if (!newBoot) return ['MANUAL', evidence + '; no new ready boot observed in the window'];
	if (!lastState) return ['MANUAL', 'new boot ' + newBoot + '; original Ear unavailable for the final read'];
	if (lastState === 'ready') return ['MANUAL', 'Ear ready on new boot ' + newBoot + '; transition was not observed'];
	return ['FAIL', 'engine ready on new boot ' + newBoot + '; same Ear ended at ' + lastState];
}

async function checkSmoke(options) {
	if (!options.smokeBin) return ['MANUAL', 'provide --smoke-bin with the deployed signed magician.bin and verify banner absence'];
	const marker = 'PASS: opened isolated tab, navigated, clicked, read back, and closed';
	const [status, stdout] = await new Promise(done => {
		// Allow the signed probe's bounded reconnect and cleanup to finish.
		execFile(options.smokeBin, ['browser-smoke'], { timeout: 75_000, maxBuffer: 32_768 }, (error, out) => {
			done([error?.code ?? (error ? 'interrupted' : 0), out]);
		});
	});
	if (status === 'ENOENT' || status === 'EACCES') return ['MANUAL', 'signed launch binary unavailable'];
	if (status !== 0 || !stdout.split(/\r?\n/).includes(marker)) {
		return ['FAIL', 'signed smoke did not report drive and cleanup success' +
			(typeof status === 'number' ? ' (exit ' + status + ')' : '')];
	}
	return options.noStrip
		? ['PASS', 'signed smoke exit 0 with drive and cleanup marker; operator confirmed no Chrome automation strip']
		: ['MANUAL', 'signed smoke exit 0 with drive and cleanup marker; inspect a visible signed lane for Chrome strip absence'];
}

async function run(options) {
	// Signed input uses the private socket and runs before this script opens any CDP connection.
	const smoke = await checkSmoke(options);
	const [startup, discovery] = await Promise.all([readStartup(), get(CDP + '/json/version')]);
	const targets = options.fixture ? await findTargets() : [];
	const ear = await checkEar(uniqueTarget(targets, EAR_PATH), startup, options.watchRestart);
	const home = uniqueTarget(targets, '/feed', '/home');
	const landing = targets.filter(target => ['/feed', '/home'].includes(target.path) && target.newDesktop);
	const [requests, tape, star, composer] = await Promise.all([
		observePage(home, HOME_OBSERVATION),
		observePage(uniqueTarget(targets, '/work'), TAPE_OBSERVATION),
		observePage(landing.length === 1 ? landing[0] : null, STAR_OBSERVATION),
		observePage(uniqueTarget(targets, '/composer'), COMPOSER_OBSERVATION)
	]);

	const checks = [
		['Go send', ['MANUAL', (composer === true ? 'fixture Composer editor present; ' : '') +
			'use a fresh fixture conversation, verify /chat/new is 2xx and the reply arrives, then delete just that fixture session']],
		['Everyday Magic', ear],
		['Home Drop', ['MANUAL', (requests === true ? 'fixture Requests present; ' : '') +
			'submit one marker only in the disposable fixture and verify Accepted plus exactly one Lite turn after reload']],
		['Wheel Run tape', ['MANUAL', (tape?.scrubber === true ? 'scrubber present; ' : '') +
			(tape?.frame === true ? 'recorded viewport loaded; ' : '') + 'verify selection, PNG and playback on a fixture run']],
		['Signed own-browser smoke', smoke],
		['Foreign CDP', ['MANUAL', 'CDP discovery ' + (discovery ? 'HTTP ' + discovery.status : 'unavailable') +
			'; approve a separate fixture connection and verify the foreign mark and Chrome strip']],
		['Teach resume', ['MANUAL', 'use a saved fixture lesson, interrupt its presenter, and verify the source scene resumes']],
		['First Days', ['MANUAL', (landing.length === 1 ? 'one fixture Welcome landing marker visible; ' : '') +
			(star === true ? 'living star present; ' : '') + 'verify the import offer, tray and one-time handoff']],
		['Composer theme', ['MANUAL', (composer === true ? 'fixture Composer editor present; ' : '') +
			'compare the dock and floating panel through Theme preview, Esc and commit']]
	];

	for (const [i, [name, [status, evidence]]] of checks.entries()) {
		console.log(status + ' ' + (i + 1) + ' ' + name + ' — ' + evidence);
	}
	if (checks.some(([, [status]]) => status === 'FAIL')) process.exitCode = 1;
}

const args = process.argv.slice(2);
if (args.length === 1 && args[0] === '--help') {
	console.log(usage);
} else {
	const options = parseOptions(args);
	if (!options || typeof WebSocket !== 'function') {
		console.error('Use valid options and Node.js 22 or later.\n' + usage);
		process.exitCode = 2;
	} else {
		await run(options);
	}
}
