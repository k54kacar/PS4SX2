// SPDX-License-Identifier: GPL-3.0+
// (AI-assisted) Screens every concept needs, coloured by its theme T:
// T = { ground, panel, ink, mute, acc, onAcc, own, r } and the fonts of the concept.
'use strict';

// Settings list with the choices and their explanation beside it.
function drawSettings(D, T, x, y, w, h, row, g, id) {
	const rowH = 62, lw = w * 0.6, top = y, seen = Math.floor(h / rowH);
	const first = ease(id + '.scroll', Math.min(Math.max(0, OPTIONS.length - seen), Math.max(0, row - Math.floor(seen / 2))));
	D.clip(x - 8, top, lw + 16, seen * rowH, () => {
		OPTIONS.forEach((o, i) => {
			const ry = top + (i - first) * rowH;
			if (ry < top - rowH || ry > top + seen * rowH) return;
			if (o.head) { D.text(o.head, x, ry + 44, 28, T.acc, { w: 700 }); return; }
			const on = i === row, own = g ? isOwn(o, g) : settingValue(o) !== o.d;
			if (on) D.rect(x - 8, ry + 2, lw + 16, rowH - 4, T.acc, T.r);
			D.text(o.n, x + 16, ry + 41, 28, on ? T.onAcc : T.ink, { max: lw * 0.55 });
			const value = o.v[settingValue(o, g)];
			D.text(on ? `◀  ${value}  ▶` : value, x + lw - 16, ry + 41, 28, on ? T.onAcc : own ? T.own : T.mute, { al: 'right', w: own ? 700 : 500, max: lw * 0.42 });
		});
	});
	const o = OPTIONS[row], px = x + lw + 72, pw = w - lw - 72, at = settingValue(o, g);
	D.para(o.n, px, y + 44, 40, T.ink, pw, { w: 700, lh: 1.15, lines: 2 });
	const used = D.para(o.t, px, y + 104, 27, T.mute, pw, { lines: 6 });
	let vy = y + 104 + used + 24;
	o.v.forEach((v, i) => {
		const on = i === at;
		if (on) D.circle(px + 12, vy - 9, 12, T.acc); else D.ring(px + 12, vy - 9, 11, T.mute, 2.5);
		D.text(v + (i === o.d ? '  (default)' : ''), px + 40, vy, 27, on ? T.ink : T.mute, { w: on ? 700 : 500, max: pw - 40 });
		vy += 46;
	});
	if (g) D.para(isOwn(o, g) ? 'Set for this game only.' : 'Follows the setting for all games.', px, vy + 14, 25, isOwn(o, g) ? T.own : T.mute, pw);
}
const settingsHints = g => [['lr', 'Change'], ['s', g ? 'Follow all games' : 'Default'], ['l2', ''], ['r2', 'Next group']];

// Settings of one game: a sheet from the right, the page stays visible beside it.
function drawPanel(D, T, id) {
	const g = S.game, x = 500 + (1 - ease(id + '.panel', 1)) * 300;
	D.rect(0, 0, W, H, 'rgba(6,9,16,.55)');
	D.rect(x, 0, W - x, H, T.ground);
	const cover = Art.get('c', g);
	D.image(cover, x + 72, 56, 84, 120, { r: 4 });
	D.text(g.t, x + 184, 108, 46, T.ink, { w: 700, max: W - x - 280 });
	D.text('Settings for this game only', x + 184, 152, 27, T.mute);
	drawSettings(D, T, x + 72, 216, W - x - 144, 744, S.panel, g, id + '.panel');
	D.hints([...settingsHints(g), ['o', 'Back']], x + 72, 1020, T.ink, T.ground);
}
function panelKey(b) {
	const i = settingsKey(b, S.panel, S.game);
	if (i >= 0) S.panel = i;
	else if (b === 'o' || b === 'op') { S.over = S.mode === 'game' ? 'pause' : null; delete Anim.v[Page.concept.id + '.panel']; }
}

function drawExit(D, T) {
	D.rect(0, 0, W, H, 'rgba(6,9,16,.62)');
	D.shadow(560, 350, 800, 380, 0.6, 40);
	D.rect(560, 350, 800, 380, T.ground, T.r * 2);
	D.text('Close PS4SX2?', W / 2, 446, 52, T.ink, { w: 700, al: 'center' });
	D.text('You go back to the PS4 home screen.', W / 2, 500, 28, T.mute, { al: 'center' });
	['Close', 'Stay'].forEach((s, i) => {
		const on = S.exit === i, x = 640 + i * 330;
		D.rect(x, 560, 310, 88, on ? T.acc : T.panel, T.r);
		D.text(s, x + 155, 615, 32, on ? T.onAcc : T.ink, { w: 700, al: 'center' });
	});
}
function exitKey(b) {
	if (b === 'left') S.exit = 0; else if (b === 'right') S.exit = 1;
	else if (b === 'o') { S.over = null; S.exit = 1; }
	else if (b === 'x') { if (S.exit === 0) say('On the PS4 the app would close now'); S.over = null; S.exit = 1; }
}

// Starting a game: its own artwork and what is really happening.
function drawLaunch(D, T) {
	const g = S.game, t = Math.min(1, (now() - S.t0) / 2200);
	Anim.live = true;
	D.image(Art.get('b', g), 0, 0, W, H, { a: 1 });
	D.gradV(0, 420, W, 660, 'rgba(6,9,16,0)', 'rgba(6,9,16,.94)');
	const logo = Art.get('l', g);
	if (logo) D.image(logo, 96, 700, 460, 170, { fit: 'contain' }); else D.text(g.t, 96, 850, 72, '#fff', { w: 700, max: 1600 });
	const step = t < 0.3 ? 'Reading the game' : t < 0.7 ? 'Starting the PS2' : S.resume ? `Loading slot ${g.saves[0].slot}, ${g.saves[0].when}` : 'Starting from the beginning';
	D.text(step, 96, 940, 30, '#dfe6ef');
	D.rect(96, 974, 900, 12, 'rgba(255,255,255,.25)', 6);
	D.rect(96, 974, Math.max(12, 900 * t), 12, T.launch || '#fff', 6);
	if (t >= 1) { S.mode = 'game'; S.pause.i = 0; S.pause.sure = ''; const s = g.saves[0]; S.pause.save = S.pause.load = s ? s.slot : 1; if (!Lib.recent.includes(g)) Lib.recent.unshift(g); else Lib.recent = [g, ...Lib.recent.filter(x => x !== g)]; g.last = 'Today, ' + clock(); }
}
// The PS2 picture: 4:3 in the middle of the TV.
function drawGame(D) {
	const g = S.game, a = settingValue(OPTIONS.find(o => o.k === 'asp'), g);
	const w = a === 0 || a === 3 ? W : a === 4 ? 1543 : 1440;
	D.rect(0, 0, W, H, '#000');
	D.image(shot(g), (W - w) / 2, 0, w, H);
	if (S.fps) { D.rect(40, 40, 330, 52, 'rgba(0,0,0,.6)', 8); D.text('50 fps, speed 100%', 58, 76, 27, '#fff'); }
}
function drawToasts(D, T) {
	const t = now() - S.toastAt;
	if (S.toast && t < 2600) {
		Anim.live = true;
		const a = Math.min(1, t / 140, (2600 - t) / 260), w = D.width(S.toast, 30, 600) + 72;
		D.alpha(a, () => { D.shadow(W / 2 - w / 2, 884, w, 76, 0.5, 24); D.rect(W / 2 - w / 2, 884, w, 76, T.toast || T.acc, T.r * 1.5); D.text(S.toast, W / 2, 933, 30, T.onToast || T.onAcc, { w: 600, al: 'center' }); });
	}
	const l = now() - S.letterAt;
	if (S.letter && l < 750 && !T.ownLetters) {
		Anim.live = true;
		D.alpha(Math.min(1, (750 - l) / 200), () => { D.rect(W / 2 - 110, 400, 220, 220, T.acc, T.r * 2); D.text(S.letter, W / 2, 562, 150, T.onAcc, { w: 700, al: 'center' }); });
	}
}

// Icons from primitives.
function icon(D, k, x, y, r, c, back) {
	if (k === 'gear') { for (let i = 0; i < 8; i++) { const a = i * Math.PI / 4; D.line(x + Math.cos(a) * r * 0.6, y + Math.sin(a) * r * 0.6, x + Math.cos(a) * r, y + Math.sin(a) * r, c, r * 0.36); } D.circle(x, y, r * 0.72, c); D.circle(x, y, r * 0.3, back); }
	else if (k === 'disc') { D.circle(x, y, r, c); D.circle(x, y, r * 0.3, back); D.circle(x, y, r * 0.14, c); D.arc(x, y, r * 0.66, -1.3, -0.3, back, r * 0.12); }
	else if (k === 'heart') { D.circle(x - r * 0.45, y - r * 0.28, r * 0.52, c); D.circle(x + r * 0.45, y - r * 0.28, r * 0.52, c); D.poly([[x - r * 0.93, y - r * 0.06], [x + r * 0.93, y - r * 0.06], [x, y + r * 0.95]], c); }
	else if (k === 'clock') { D.circle(x, y, r, c); D.line(x, y, x, y - r * 0.6, back, r * 0.17); D.line(x - r * 0.07, y, x + r * 0.45, y, back, r * 0.17); }
	else if (k === 'grid') { for (let i = 0; i < 4; i++) D.rect(x - r * 0.9 + (i % 2) * r, y - r * 0.9 + (i >> 1) * r, r * 0.8, r * 0.8, c, r * 0.14); }
	else if (k === 'net') { D.rect(x - r * 0.45, y - r, r * 0.9, r * 0.66, c, r * 0.12); D.rect(x - r, y + r * 0.34, r * 0.9, r * 0.66, c, r * 0.12); D.rect(x + r * 0.1, y + r * 0.34, r * 0.9, r * 0.66, c, r * 0.12); D.line(x, y - r * 0.4, x, y + r * 0.05, c, r * 0.14); D.line(x - r * 0.6, y + r * 0.05, x + r * 0.6, y + r * 0.05, c, r * 0.14); D.line(x - r * 0.55, y, x - r * 0.55, y + r * 0.4, c, r * 0.14); D.line(x + r * 0.55, y, x + r * 0.55, y + r * 0.4, c, r * 0.14); }
	else if (k === 'exit') { D.rect(x - r * 0.8, y - r * 0.9, r, r * 1.8, c, r * 0.12); D.line(x + r * 0.1, y, x + r, y, c, r * 0.2); D.poly([[x + r * 0.55, y - r * 0.4], [x + r * 1.05, y], [x + r * 0.55, y + r * 0.4]], c); }
	else if (k === 'play') D.poly([[x - r * 0.6, y - r * 0.85], [x + r * 0.9, y], [x - r * 0.6, y + r * 0.85]], c);
	else if (k === 'save' || k === 'load') { const s = k === 'save' ? 1 : -1; D.rect(x - r * 0.85, y - r * 0.85, r * 1.7, r * 1.7, c, r * 0.2); D.line(x, y - r * 0.45 * s, x, y + r * 0.2 * s, back, r * 0.2); D.poly([[x - r * 0.42, y + r * 0.05 * s], [x + r * 0.42, y + r * 0.05 * s], [x, y + r * 0.55 * s]], back); }
	else if (k === 'screen') { D.rect(x - r, y - r * 0.75, r * 2, r * 1.3, c, r * 0.16); D.rect(x - r * 0.75, y - r * 0.52, r * 1.5, r * 0.84, back); D.rect(x - r * 0.45, y + r * 0.66, r * 0.9, r * 0.18, c); }
	else if (k === 'fps') { D.arc(x, y + r * 0.25, r * 0.85, Math.PI, 0, c, r * 0.24); D.line(x, y + r * 0.25, x + r * 0.5, y - r * 0.3, c, r * 0.18); }
}
const PAUSE_ICON = { resume: 'play', save: 'save', load: 'load', res: 'screen', asp: 'screen', fps: 'fps', settings: 'gear', menu: 'grid', close: 'exit' };
