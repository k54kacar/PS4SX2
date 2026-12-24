// SPDX-License-Identifier: GPL-3.0+
// (AI-assisted) Concept 3, Crossbar: the PS3's cross as RetroArch uses it, under a sky that follows the time of day.
'use strict';
const SKIES = [ // from hour, top, bottom, far hill, near hill, sun or moon
	[0, '#0a1330', '#28416e', '#1a2c50', '#0f1c38', '#e8edf7'], [6, '#38407c', '#b0607a', '#6d4568', '#3c2d50', '#ffe0b8'],
	[9, '#1a5a9e', '#3f86b8', '#2c6a8c', '#1c4a68', '#fff3cf'], [18, '#2a2c62', '#b5523f', '#6e3644', '#3a2238', '#ffcf8f'], [21, '#0a1330', '#28416e', '#1a2c50', '#0f1c38', '#e8edf7']];
Concepts.push({
	id: 'crossbar', name: 'Crossbar', fonts: ['Lexend', [400, 500, 700]],
	line: 'Left and right for the kind, up and down for the game. The sky follows your clock.',
	from: 'RetroArch\'s XMB menu, and the PS3 itself',
	good: 'Only the D-pad, one thumb. Settings are part of the same cross.',
	bad: 'Shows few titles at once, and the look is familiar rather than new.',
	T: { ground: '#1b2f57', panel: '#2b437266', ink: '#ffffff', mute: '#c9d5ea', acc: '#ffffff', onAcc: '#1b2f57', own: '#ffd166', r: 12 },
	s: { c: 3, i: [1, 0, 0, 0, 0, 0], inside: false },
	cats: [['gear', 'Settings'], ['disc', 'Disc'], ['heart', 'Favorites'], ['clock', 'Recent'], ['grid', 'All games'], ['net', 'On the network']],
	list(c = this.s.c) { return c === 2 ? favorites() : c === 3 ? Lib.recent : c === 4 ? Lib.all : c === 5 ? Lib.all.filter(g => g.lan) : []; },
	sky() { const h = hourNow(); return SKIES.filter(x => x[0] <= h).pop(); },
	key(b) {
		const s = this.s, l = this.list(), i = Math.min(s.i[s.c], Math.max(0, l.length - 1));
		if (s.inside) { const j = settingsKey(b, s.i[0]); if (j >= 0) s.i[0] = j; else if (b === 'o' || b === 'x') s.inside = false; return; }
		if (b === 'left' || b === 'l1') { s.c = Math.max(0, s.c - 1); return; }
		if (b === 'right' || b === 'r1') { s.c = Math.min(5, s.c + 1); return; }
		if (b === 'o') { if (s.c !== 3) s.c = 3; else S.over = 'exit'; return; }
		if (s.c === 0) { if (b === 'x') s.inside = true; else { const j = settingsKey(b, s.i[0]); if (j >= 0) s.i[0] = j; } return; }
		if (s.c === 1) { discKey(b); return; }
		if (b === 'up') s.i[s.c] = Math.max(0, i - 1); else if (b === 'down') s.i[s.c] = Math.min(l.length - 1, i + 1);
		else if (b === 'l2' || b === 'r2') { s.i[s.c] = jump(l, i, b === 'r2' ? 1 : -1); if (Math.abs(s.i[s.c] - i) > 10) Anim.v['cross.i' + s.c] = s.i[s.c] + (s.i[s.c] > i ? -3 : 3); }
		else gameKey(b, l[i]);
	},
	scene(D) {
		const [, top, low, far, near, sun] = this.sky(), h = hourNow(), night = h >= 21 || h < 6;
		D.gradV(0, 0, W, H, top, low);
		if (night) for (let i = 1; i < 60; i++) D.circle((i * 0.61803 % 1) * W, (i * 0.75488 % 1) * 660, 1.4 + (i * 0.569 % 1) * 1.5, 'rgba(255,255,255,.6)');
		const t = night ? ((h + 3) % 24) / 9 : (h - 6) / 15, sx = 800 + 760 * t, sy = 232 - Math.sin(t * Math.PI) * 60;
		D.circle(sx, sy, 128, hex(sun, 0.12)); D.circle(sx, sy, 92, hex(sun, 0.16)); D.circle(sx, sy, 58, hex(sun, night ? 0.9 : 0.75));
		D.poly([[0, 850], [210, 770], [430, 822], [700, 720], [960, 800], [1210, 742], [1500, 826], [1740, 760], [W, 806], [W, H], [0, H]], hex(far, 0.8));
		D.poly([[0, 960], [300, 900], [640, 952], [980, 884], [1330, 950], [1640, 896], [W, 944], [W, H], [0, H]], near);
	},
	draw(D) {
		const s = this.s, T = { ...this.T, ground: this.sky()[1], onAcc: this.sky()[4] }, h = hourNow(), l = this.list();
		this.scene(D);
		D.text(h < 6 || h >= 22 ? 'Good night' : h < 12 ? 'Good morning' : h < 18 ? 'Good afternoon' : 'Good evening', 96, 104, 40, '#fff', { w: 500 });
		D.text(clock(), W - 96, 104, 40, '#fff', { al: 'right', w: 500 });
		const ax = 430, ay = 372, at = ease('cross.c', s.c, 15), g = s.c > 1 ? l[Math.min(s.i[s.c], l.length - 1)] : null;
		// Column: earlier items above the bar, later ones below it.
		const row = (d, title, sub, art, g2) => {
			const q = Math.min(1, Math.abs(d)), big = 1 - q, y = d >= 0 ? 622 + d * 86 + Math.min(1, d) * 82 : 622 + d * 346;
			if (y > 930 || d < -1.6) return;
			const cw = 58 + big * 110, ch = cw * 1.43, a = d < 0 ? Math.max(0, 1 + d * 1.6) : 1 - Math.max(0, d - 1) * 0.14;
			D.alpha(a, () => {
				if (art) { if (big > 0.5) D.shadow(ax - cw / 2, y - ch / 2 + 6, cw, ch, 0.5, 26); D.image(art, ax - cw / 2, y - ch / 2, cw, ch, { r: 5 }); }
				D.text(title, ax + 64 + big * 56, y + (big > 0.5 ? 2 : 11), 30 + big * 16, '#fff', { w: big > 0.5 ? 700 : 400, max: big > 0.5 ? 700 : 640 });
				if (big > 0.5 && sub) D.text(sub, ax + 120, y + 48, 27, '#e3eaf6', { w: 400, max: 700 });
				if (g2 && g2.fav && big > 0.5) icon(D, 'heart', ax + 134, y - 62, 14, '#ff8296', '#fff');
			});
		};
		const p = ease('cross.i' + s.c, s.c === 0 ? s.i[0] : Math.min(s.i[s.c], Math.max(0, l.length - 1)), 16);
		if (s.c === 0) {
			OPTIONS.forEach((o, i) => { if (Math.abs(i - p) > 6) return; const d = i - p; if (o.head) row(d, o.head, '', null); else row(d, o.n, Math.abs(d) < 0.5 ? (s.inside ? `◀  ${o.v[settingValue(o)]}  ▶` : o.v[settingValue(o)]) : '', null); });
			const o = OPTIONS[s.i[0]];
			D.rect(1240, 476, 584, 438, 'rgba(8,16,38,.55)', 16);
			const u = D.para(o.t, 1280, 536, 27, '#fff', 504, { w: 400, lines: 5 });
			D.text(`Default: ${o.v[o.d]}`, 1280, 558 + u, 26, '#c9d5ea', { w: 500, max: 504 });
		} else if (s.c === 1) {
			row(0, S.drive ? S.drive.t : 'No disc in the drive', discLine(), S.drive ? Art.get('c', S.drive) : null);
			if (S.drive) { D.disc(1530, 640, 200, S.copy ? now() / 500 : 0.4, S.drive.ink); if (S.copy) { Anim.live = true; D.arc(1530, 640, 212, -1.57, -1.57 + 6.28 * copyDone(), '#fff', 10); } } else D.ring(1530, 640, 200, 'rgba(255,255,255,.5)', 4);
		} else if (!l.length) row(0, 'Nothing here yet', 'Press □ on a game to make it a favorite.', null);
		else {
			for (let i = Math.max(0, Math.floor(p) - 3); i < Math.min(l.length, p + 5); i++) row(i - p, l[i].t, playLine(l[i]), Art.get('c', l[i]), l[i]);
			D.shadow(1240, 486, 584, 438, 0.5, 40);
			D.image(shot(g), 1240, 476, 584, 438, { r: 14 });
			D.text(`${Math.min(s.i[s.c], l.length - 1) + 1} of ${l.length}`, 1824, 962, 27, '#fff', { al: 'right' });
		}
		// Bar of categories.
		this.cats.forEach(([k, n], i) => {
			const d = i - at, x = ax + d * 216, on = Math.max(0, 1 - Math.abs(d));
			if (x < -80 || x > W + 80) return;
			const sky = mix(this.sky()[1], this.sky()[2], 0.35);
			icon(D, k, x, ay, 30 + on * 16, mix(sky, '#ffffff', 0.62 + 0.38 * on), sky);
			if (on > 0.5) D.text(n, x, ay + 90, 28, '#fff', { al: 'center', w: 700 });
		});
		const hints = s.c === 0 ? (s.inside ? settingsHints() : [['x', 'Change'], ['l2', ''], ['r2', 'Next group']]) : s.c === 1 ? discHints() : g ? [['x', playHint(g)], ...(g.saves.length ? [['t', 'Start over']] : []), ['s', g.fav ? 'Remove favorite' : 'Favorite'], ['op', 'Settings for this game'], ['l2', ''], ['r2', 'Next letter']] : [];
		D.hints(hints, 96, 1024, '#fff', this.sky()[4]);
	},
	pauseDraw(D) {
		const p = S.pause, g = S.game, e = ease('cross.pause', 1, 12), at = ease('cross.pi', p.i, 16), r = PAUSE[p.i];
		drawGame(D);
		D.rect(0, 0, W, H, `rgba(8,16,40,${0.45 * e})`);
		D.gradH(0, 0, 1300, H, `rgba(8,16,40,${0.86 * e})`, 'rgba(8,16,40,0)');
		D.alpha(e, () => {
			D.text(g.t, 96, 104, 40, '#fff', { w: 500, max: 1300 });
			PAUSE.forEach((q, i) => {
				const d = i - at, y = 520 + d * 92 + Math.sign(d) * Math.min(1, Math.abs(d)) * 34, on = Math.max(0, 1 - Math.abs(d));
				if (y < 170 || y > 940) return;
				D.alpha(on > 0.5 ? 1 : 0.7, () => { icon(D, PAUSE_ICON[q.k], 190, y, 22 + on * 16, '#fff', '#15264a'); D.text(q.n, 270, y + (on > 0.5 && pauseValue(q.k) ? -4 : 12), 32 + on * 14, '#fff', { w: on > 0.5 ? 700 : 400 }); if (on > 0.5 && pauseValue(q.k)) D.text(`◀  ${pauseValue(q.k)}  ▶`, 270, y + 40, 28, '#e3eaf6', { w: 400 }); });
			});
			D.hints([['x', r.n], ['lr', 'Change'], ['o', 'Resume']], 96, 1024, '#fff', '#15264a');
		});
	},
	pauseKey(b) { pauseKey(b, false); },
});
