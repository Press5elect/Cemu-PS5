// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - Phone GamePad in a real browser, as a phone: node run-phone-test.js PHONE_HOST OUT
// The page is opened at 10.77.0.1, which the browser is told is this computer: an address like the console's,
// so it is plain HTTP without a secure context (localhost would be one).
'use strict';
const { spawn } = require('child_process');
const net = require('net'), fs = require('fs'), readline = require('readline');
const { chromium, devices } = require('playwright');
const [, , host, out] = process.argv;
fs.mkdirSync(out, { recursive: true });
const ip = '10.77.0.1';
const KEY = 'abcd-efgh-jkmn-2', KEY2 = 'zzzz-efgh-jkmn-2', PORT = 20000 + process.pid % 20000;
const sleep = ms => new Promise(r => setTimeout(r, ms));
let failed = 0;
const check = (ok, what) => { console.log(`phone: ${what}: ${ok ? 'passed' : 'FAILED'}`); if (!ok) failed++; };

class Host {
	constructor(key) {
		this.p = spawn(host, [String(PORT), key], { stdio: ['pipe', 'pipe', 'inherit'] });
		this.waiting = []; this.log = [];
		readline.createInterface({ input: this.p.stdout }).on('line', l => { if (l.startsWith('log ')) this.log.push(l.slice(4)); else this.waiting.shift()?.(l); });
		this.p.on('exit', c => { this.code = c; });
	}
	ask(line) { return new Promise((yes, no) => { const t = setTimeout(() => no(new Error('no answer to ' + line)), 8000); this.waiting.push(l => { clearTimeout(t); yes(l); }); this.p.stdin.write(line + '\n'); }); }
	async stats() { return Object.fromEntries((await this.ask('stats')).split(' ').slice(1).map(p => { const [k, v] = p.split('='); return [k, +v]; })); }
	async touch() { const [, d, x, y] = (await this.ask('touch')).split(' '); return { down: d === '1', x: +x, y: +y }; }
	async quit() { await this.ask('quit'); while (this.code === undefined) await sleep(20); return this.code; }
}
const text = page => page.evaluate(() => document.getElementById('say').hidden ? '' : document.getElementById('card').innerText);
const until = async (what, f, ms = 6000) => { const end = Date.now() + ms; let v; while (Date.now() < end) { v = await f(); if (v) return v; await sleep(30); } return v; };
// the picture's number, read from the squares along its top
const number = page => page.evaluate(() => { const d = cx.getImageData(0, 20, cv.width, 1).data; let n = 0; for (let i = 0; i < 16; i++) if (d[Math.round((i + .5) * cv.width / 16) * 4] > 127) n |= 1 << i; return n; });
// a raw client: what comes back until the server closes, or the time is up
const raw = (send, ms = 9000) => new Promise(done => { const s = net.connect(PORT, '127.0.0.1'); let got = Buffer.alloc(0); const from = Date.now(); const end = () => { s.destroy(); done({ got: got.toString('latin1'), ms: Date.now() - from }); }; const t = setTimeout(end, ms); s.on('data', d => { got = Buffer.concat([got, d]); }); s.on('close', () => { clearTimeout(t); end(); }); s.on('error', () => {}); s.on('connect', () => send(s)); });
const hello = key => `GET /ws?key=${key} HTTP/1.1\r\nHost: x\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Version: 13\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n\r\n`;

(async () => {
	let h = new Host(KEY);
	const browser = await chromium.launch({ args: [`--host-resolver-rules=MAP ${ip} 127.0.0.1`] });
	const phone = devices['Pixel 7 landscape'];
	const context = await browser.newContext({ ...phone });
	const page = await context.newPage();
	const elsewhere = [], errors = [];
	page.on('request', r => { if (!r.url().startsWith(`http://${ip}:${PORT}/`) && !/^(blob|data):/.test(r.url())) elsewhere.push(r.url()); });
	page.on('pageerror', e => errors.push(String(e)));
	const url = key => `http://${ip}:${PORT}/${key ? '#' + key : ''}`;

	await page.goto(url(''));
	check(/Scan the QR code again/.test(await text(page)) && !await page.evaluate(() => isSecureContext), 'without a key the page says to scan the code (plain HTTP, no secure context)');
	const wrong = await context.newPage(); await wrong.goto(url(KEY2));
	check(await until('', async () => /The key has changed/.test(await text(wrong))), 'a wrong key is refused and the page says so');
	await wrong.close();
	await page.goto('about:blank'); await page.goto(url(KEY));
	check(await until('', async () => /Start a game/.test(await text(page))), 'connected without a game: says to start one');
	await page.screenshot({ path: `${out}/phone-no-game.png` });
	await h.ask('state 1');
	check(await until('', async () => /has not drawn on the GamePad/.test(await text(page))), 'a game without a GamePad picture: says so');
	await h.ask('state 2');
	check(await until('', async () => await text(page) === ''), 'the picture is shown');
	await sleep(500); await h.stats();
	const first = await number(page); await sleep(4000); const lastNumber = await number(page); const s = await h.stats();
	console.log(`phone: ${(s.sent / s.seconds).toFixed(1)} pictures a second, ${(s.bytes / s.sent / 1024).toFixed(0)} KiB each, ${(s.bytes * 8 / s.seconds / 1e6).toFixed(1)} Mbit/s; JPEG ${s.encode.toFixed(2)} ms; on the phone's screen after ${s.shown.toFixed(1)} ms (worst ${s.worst.toFixed(0)})`);
	check(((lastNumber - first) & 0xffff) > 60 && s.sent / s.seconds > 20, 'the pictures move');
	await page.screenshot({ path: `${out}/phone-picture.png` });
	const box = await page.evaluate(() => { const r = cv.getBoundingClientRect(); return { x: r.left, y: r.top, w: r.width, h: r.height, iw: innerWidth, ih: innerHeight }; });
	check(Math.abs(box.w / box.h - 854 / 480) < .01 && (Math.abs(box.h - box.ih) < 1 || Math.abs(box.w - box.iw) < 1), 'the picture fills the screen in its own shape');

	// one finger
	const cdp = await context.newCDPSession(page);
	const finger = (type, ...points) => cdp.send('Input.dispatchTouchEvent', { type, touchPoints: points.map(([fx, fy, id]) => ({ x: box.x + fx * box.w, y: box.y + fy * box.h, id })) });
	const near = (t, x, y) => t.down && Math.abs(t.x - x) < .004 && Math.abs(t.y - y) < .004;
	await finger('touchStart', [.25, .75, 1]);
	check(await until('', async () => near(await h.touch(), .25, .75), 1500), 'a finger down is a touch there');
	await finger('touchMove', [.9, .1, 1]);
	check(await until('', async () => near(await h.touch(), .9, .1), 1500), 'it moves with the finger');
	await finger('touchStart', [.9, .1, 1], [.2, .2, 2]); await sleep(150);
	check(near(await h.touch(), .9, .1), 'a second finger changes nothing');
	await finger('touchEnd');
	check(await until('', async () => !(await h.touch()).down, 1500), 'lifted: let go');
	await finger('touchStart', [.5, .5, 1]); await finger('touchEnd'); await sleep(200);
	check((await h.touch()).down, 'a quick tap is seen even when the game looks late'); await sleep(80);
	check(!(await h.touch()).down, 'and let go after it');
	await finger('touchStart', [.4, .4, 1]); await until('', async () => (await h.touch()).down, 1500);
	await h.ask('state 0');
	check(!(await h.touch()).down, 'the game ends with the finger down: let go');
	await finger('touchEnd'); await h.ask('state 2');
	check(await until('', async () => await text(page) === ''), 'and the next game is shown');

	// nothing moves: nothing is sent, and a new phone still gets the picture
	await h.ask('still 1'); await sleep(500); await h.stats(); await sleep(1000); const quiet = await h.stats();
	check(quiet.sent === 0 && quiet.same > 20, 'an unchanged picture is not sent again');
	const other = await context.newPage(); await other.goto(url(KEY));
	check(await until('', async () => await text(other) === ''), 'a second phone takes over and gets the picture, though it did not change');
	check(await until('', async () => /Another phone is connected/.test(await text(page))), 'the first is told');
	await page.screenshot({ path: `${out}/phone-other.png` });
	await sleep(1500); check(await text(other) === '' && /Another phone/.test(await text(page)), 'and the two do not take turns');
	await page.click('#b');
	check(await until('', async () => await text(page) === '' && /Another phone/.test(await text(other))), 'its button brings it back');
	await other.close(); await h.ask('still 0');

	// a slow phone: the game goes on at its own rate and the pictures get fewer, not later and later
	await cdp.send('Emulation.setCPUThrottlingRate', { rate: 20 }); await sleep(1000); await h.stats(); await sleep(4000); const slow = await h.stats();
	await cdp.send('Emulation.setCPUThrottlingRate', { rate: 1 });
	console.log(`phone: a phone 20 times slower: ${(slow.sent / slow.seconds).toFixed(1)} pictures a second, shown after ${slow.shown.toFixed(0)} ms (worst ${slow.worst.toFixed(0)}); the game ${(slow.asked / slow.seconds).toFixed(1)}`);
	check(slow.asked / slow.seconds > 55 && slow.shown < 1500, 'a slow phone does not slow the game, and the delay does not grow');

	// the console goes away and comes back
	check(await h.quit() === 0, 'turned off with a phone there: ends');
	check(await until('', async () => /Connection lost|Looking for your PS5/.test(await text(page))), 'the page says the connection is lost');
	h = new Host(KEY); await h.ask('state 2');
	check(await until('', async () => await text(page) === '', 9000), 'and connects again by itself');
	await h.ask('key ' + KEY2);
	check(await until('', async () => /The key has changed/.test(await text(page))), 'a new key shuts the phone out');
	await h.ask('key ' + KEY);

	// what is not the page
	const tries = await Promise.all([
		raw(s => s.write('GET /../../etc/passwd HTTP/1.1\r\n\r\n')), raw(s => s.write('POST / HTTP/1.1\r\n\r\n')),
		raw(s => s.write('GET / HTTP/1.1\r\nX: ' + 'a'.repeat(20000))), raw(s => s.write('GET /')),
		raw(s => s.write('GET /ws?key=' + KEY + ' HTTP/1.1\r\n\r\n')),
	]);
	check(/^HTTP\/1.1 404/.test(tries[0].got) && /405/.test(tries[1].got) && tries[2].got === '' && tries[3].got === '' && tries[3].ms < 7000 && /400/.test(tries[4].got), 'other requests are refused, endless and unfinished ones dropped');
	const accepted = await raw(s => { s.write(hello(KEY)); setTimeout(() => s.write(Buffer.from([0x82, 1, 2])), 200); setTimeout(() => s.write(Buffer.from([1, 2, 3, 4])), 250); });
	check(accepted.got.includes('s3pPLMBiTxaQ9kYGzzhZRbK+xOo=') && accepted.ms < 2000, "RFC 6455's own example is answered right; a message no browser sends ends the connection");
	const big = await raw(s => { s.write(hello(KEY)); setTimeout(() => s.write(Buffer.concat([Buffer.from([0x82, 0xff]), Buffer.alloc(9000, 0x7f)])), 200); });
	check(big.ms < 2000, 'nor is a huge one read');
	const silent = await raw(s => s.write(hello(KEY)));
	check(silent.ms > 5000 && silent.ms < 8000, 'a phone that is silent for six seconds is let go');
	const many = Array.from({ length: 30 }, () => net.connect(PORT, '127.0.0.1')); many.forEach(m => m.on('error', () => {})); await sleep(300); many.forEach(m => m.destroy()); await sleep(700);
	await page.goto('about:blank'); await page.goto(url(KEY));
	check(await until('', async () => await text(page) === ''), 'thirty connections at once, and the phone still gets in');
	check(elsewhere.length === 0, 'the page asks for nothing from anywhere else ' + elsewhere.join(' '));
	check(errors.length === 0, 'no error in the page ' + errors.join(' '));
	// the pictures for the eye: upright, and the iPhone's screen
	for (const [name, d] of [['upright', 'Pixel 7'], ['iphone', 'iPhone 15 Pro landscape']]) {
		const { defaultBrowserType, ...o } = devices[d]; const c = await browser.newContext(o), p = await c.newPage(); await p.goto(url(KEY));
		check(await until('', async () => await text(p) === ''), `shown on ${d}`); await sleep(200); await p.screenshot({ path: `${out}/phone-${name}.png` }); await c.close();
	}
	await browser.close();
	check(await h.quit() === 0, 'ends');
	console.log(`phone: ${failed ? failed + ' FAILED' : 'all passed'}`);
	process.exit(failed ? 1 : 0);
})().catch(e => { console.log('phone: ' + e.stack + ': FAILED'); process.exit(1); });
