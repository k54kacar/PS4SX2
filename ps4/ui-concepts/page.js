// SPDX-License-Identifier: GPL-3.0+
// (AI-assisted) The page around the concepts: input, drawing loop, previews.
'use strict';
const $ = id => document.getElementById(id);
const canvas = $('screen'), pen = new Draw(canvas.getContext('2d'));
const Page = { concept: Concepts[0], dirty: true, last: 0, asleep: true };

function wake() { Page.dirty = true; if (Page.asleep) { Page.asleep = false; Page.last = now(); requestAnimationFrame(frame); } }

// Everything that is not a concept's own page: launch, game, pause, panel, exit.
function paint(D, c) {
	D.reset();
	D.font = c.fonts[0];
	if (S.mode === 'launch') drawLaunch(D, c.T);
	else if (S.mode === 'game' && S.over !== 'pause' && S.over !== 'panel') {
		drawGame(D);
		D.rect(W / 2 - 430, 968, 860, 64, 'rgba(0,0,0,.7)', 12);
		D.text('Your game runs here. OPTIONS opens the pause menu.', W / 2, 1010, 28, '#fff', { al: 'center' });
	} else if (S.mode === 'game') c.pauseDraw(D);
	else c.draw(D);
	if (S.over === 'panel') drawPanel(D, c.T, c.id);
	if (S.over === 'exit') drawExit(D, c.T);
	drawToasts(D, c.T);
}
function frame(t) {
	Anim.dt = Math.min(50, Math.max(1, t - Page.last));
	Page.last = t;
	Anim.live = Page.dirty = false;
	paint(pen, Page.concept);
	if (S.copy && copyDone() >= 1) { S.copy = 0; say(`${S.drive.t} is now on this PS4`); wake(); }
	if (Anim.live || Page.dirty) requestAnimationFrame(frame); else Page.asleep = true;
}

function press(b) {
	S.presses++;
	const c = Page.concept;
	if (S.over === 'exit') exitKey(b);
	else if (S.over === 'panel') panelKey(b);
	else if (S.mode === 'launch') { /* starting */ }
	else if (S.mode === 'game') { if (S.over === 'pause') c.pauseKey(b); else if (b === 'op') { S.over = 'pause'; S.pause.i = 0; S.pause.sure = S.pause.pick = ''; } if (S.over !== 'pause') for (const k of ['stage', 'shelf', 'cross', 'index', 'four']) delete Anim.v[k + '.pause']; }
	else c.key(b);
	wake();
}

// Direction keys repeat like GameMenu.cpp does; the other buttons fire once.
const held = {};
function down(b) { if (held[b]) return; press(b); held[b] = 'up down left right l2 r2'.includes(b) ? setTimeout(function again() { press(b); held[b] = setTimeout(again, 85); }, 380) : 1; }
function up(b) { clearTimeout(held[b]); delete held[b]; }
const KEYS = { ArrowUp: 'up', ArrowDown: 'down', ArrowLeft: 'left', ArrowRight: 'right', Enter: 'x', KeyS: 'x', Escape: 'o', Backspace: 'o', KeyD: 'o', KeyA: 's', KeyW: 't', KeyQ: 'l1', KeyE: 'r1', KeyZ: 'l2', KeyC: 'r2', KeyO: 'op', Space: 'op', KeyT: 'tp' };
addEventListener('keydown', e => {
	if (e.ctrlKey || e.metaKey || e.altKey) return;
	if (/^Digit[1-5]$/.test(e.code)) { choose(Concepts[e.code[5] - 1].id); return; }
	const b = KEYS[e.code];
	if (!b || (e.target !== document.body && /^(Enter|Space)$/.test(e.code) && e.target.closest('button,a,input,select,summary')) || e.target.closest?.('select')) return;
	e.preventDefault();
	if (!e.repeat) down(b);
});
addEventListener('keyup', e => { const b = KEYS[e.code]; if (b) up(b); });
addEventListener('blur', () => Object.keys(held).forEach(up));
document.querySelectorAll('[data-b]').forEach(el => {
	el.addEventListener('pointerdown', e => { e.preventDefault(); down(el.dataset.b); });
	for (const n of ['pointerup', 'pointerleave', 'pointercancel']) el.addEventListener(n, () => up(el.dataset.b));
	el.addEventListener('click', e => { if (e.detail === 0) press(el.dataset.b); });
});
// A connected controller; the browser may refuse it inside an embedded page.
const PADS = ['x', 'o', 's', 't', 'l1', 'r1', 'l2', 'r2', null, 'op', null, null, 'up', 'down', 'left', 'right', null, 'tp'];
let padState = {};
function readPad() {
	let pad = null;
	try { pad = [...navigator.getGamepads()].find(p => p && p.connected); } catch { return; }
	if (pad) {
		const on = {};
		pad.buttons.forEach((q, i) => { if (PADS[i] && (q.pressed || q.value > 0.5)) on[PADS[i]] = 1; });
		if (pad.axes[0] < -0.55) on.left = 1; if (pad.axes[0] > 0.55) on.right = 1; if (pad.axes[1] < -0.55) on.up = 1; if (pad.axes[1] > 0.55) on.down = 1;
		for (const b in on) if (!padState[b]) down(b);
		for (const b in padState) if (!on[b]) up(b);
		padState = on;
	}
	requestAnimationFrame(readPad);
}
addEventListener('gamepadconnected', () => { $('padnote').textContent = 'Controller connected. Use it as you would on the PS4.'; });
readPad();

function choose(id) {
	const c = Concepts.find(q => q.id === id) || Concepts[0];
	Page.concept = c;
	S.mode = 'menu'; S.over = null; S.toast = ''; S.letter = '';
	document.querySelectorAll('[data-c]').forEach(el => el.setAttribute('aria-pressed', el.dataset.c === c.id));
	$('name').textContent = c.name; $('line').textContent = c.line; $('from').textContent = c.from; $('good').textContent = c.good; $('bad').textContent = c.bad;
	$('time').hidden = c.id !== 'crossbar';
	if (location.hash.slice(1) !== c.id) history.replaceState(null, '', '#' + c.id);
	wake();
}
addEventListener('hashchange', () => choose(location.hash.slice(1)));

// Previews are the concepts themselves, drawn small.
function previews() {
	const keep = [S.mode, S.over, S.toast, S.letter, Anim.live];
	S.mode = 'menu'; S.over = null; S.toast = S.letter = '';
	for (const c of Concepts) {
		const el = document.querySelector(`[data-c="${c.id}"] canvas`), g = el.getContext('2d');
		g.setTransform(el.width / W, 0, 0, el.height / H, 0, 0);
		paint(new Draw(g), c);
	}
	[S.mode, S.over, S.toast, S.letter, Anim.live] = keep;
}
let previewTimer = 0;
const later = () => { clearTimeout(previewTimer); previewTimer = setTimeout(() => { if (S.mode === 'menu') previews(); }, 400); };

function begin() {
	loadLibrary();
	for (const c of Concepts) c.begin?.();
	$('source').textContent = Lib.real ? `Showing your own library: ${Lib.all.length} games with your artwork. Play history and saves are examples.` : 'Example library with drawn covers. Play history and saves are examples.';
	$('own').hidden = Lib.real;
	choose(location.hash.slice(1));
	previews(); later();
	setTimeout(previews, 1500);
}
$('picker').innerHTML = Concepts.map((c, i) => `<button type="button" data-c="${c.id}" aria-pressed="false"><canvas width="480" height="270" aria-hidden="true"></canvas><span>${i + 1}. ${c.name}</span></button>`).join('');
// Counted by a search over every game in a 218-game library; "Now" follows GameMenu.cpp (4 columns, no letter jumps).
$('bars').innerHTML = [['Index', 5.6, 10], ['Four buttons', 7.8, 12], ['Crossbar', 11.1, 23], ['Stage', 12, 27], ['Shelf', 12, 27], ['The menu now', 31.2, 59]]
	.map(([n, avg, max]) => `<div class="bar${n === 'The menu now' ? ' old' : ''}"><span>${n}</span><i style="width:${avg / 31.2 * 100}%"></i><b>${avg}</b><small>at most ${max}</small></div>`).join('');
$('picker').addEventListener('click', e => { const b = e.target.closest('[data-c]'); if (b) { choose(b.dataset.c); b.blur(); } });
$('full').addEventListener('click', () => { const f = document.fullscreenElement ? document.exitFullscreen() : $('stage').requestFullscreen(); f.catch?.(() => { $('padnote').textContent = 'Full screen is not allowed here.'; }); $('full').blur(); });
$('hour').addEventListener('change', e => { S.hour = e.target.value === '' ? null : +e.target.value; wake(); later(); e.target.blur(); });
$('files').addEventListener('change', e => {
	const kinds = { COV: 'c', BG: 'b', LGO: 'l', SCR: 's', SCR2: 'z' };
	let n = 0;
	for (const f of e.target.files) { const m = f.name.match(/^([A-Z]{4}_\d{3}\.\d{2})_(COV|BG|LGO|SCR2|SCR)\.(png|jpg|webp)$/i); if (m && Lib.all.some(g => g.s === m[1])) { Art.files.set(kinds[m[2].toUpperCase()] + m[1], URL.createObjectURL(f)); n++; } }
	Art.held.clear();
	$('source').textContent = n ? `${n} pictures from your folder. They stay in this browser.` : 'No matching pictures in that folder. Choose the ART folder with names like SLES_511.56_COV.png.';
	wake(); later();
});
Promise.all(Concepts.flatMap(c => c.fonts[1].map(w => document.fonts.load(`${w} 40px "${c.fonts[0]}"`).catch(() => 0)))).then(() => { wake(); later(); });
begin();
