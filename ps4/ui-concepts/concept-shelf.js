// SPDX-License-Identifier: GPL-3.0+
// (AI-assisted) Concept 2, Shelf: your games as a real shelf in a sunny room. Everything on one screen.
'use strict';
Concepts.push({
	id: 'shelf', name: 'Shelf', fonts: ['Barlow Condensed', [500, 600, 700]],
	line: 'A real game shelf in daylight. No pages: everything stands on one wall.',
	from: 'PCSX2\'s cover grid and PS5SX2\'s "shelf", taken literally',
	good: 'About 40 games in view, and the only one with no pages to switch.',
	bad: 'Bright in a dark room, and you read titles on their side.',
	T: { ground: '#e9f1f0', panel: '#cfdfde', ink: '#12303a', mute: '#3f5d66', acc: '#12303a', onAcc: '#ffffff', own: '#a3341f', r: 6, launch: '#f0d9b4' },
	s: { row: 0, top: 0, i: 0, fav: false, set: 1, page: '' },
	list() { const f = favorites(); return this.s.fav && f.length ? f : Lib.all; },
	front() { return [...Lib.recent.slice(0, 6).map(g => ({ g })), { disc: 1 }, { gear: 1 }]; },
	key(b) {
		const s = this.s, l = this.list(), f = this.front();
		if (s.page === 'set') { const i = settingsKey(b, s.set); if (i >= 0) s.set = i; else if (b === 'o') s.page = ''; return; }
		if (b === 'l1' || b === 'r1') { s.fav = !s.fav; s.i = 0; s.row = 1; if (s.fav && !favorites().length) { s.fav = false; say('No favorites yet. Press □ on a game to add one.'); } return; }
		if (b === 'o') { if (s.row) s.row = 0; else S.over = 'exit'; return; }
		if (b === 'l2' || b === 'r2') { if (s.row) s.i = jump(l, Math.min(s.i, l.length - 1), b === 'r2' ? 1 : -1); s.row = 1; return; }
		if (b === 'up') s.row = 0; else if (b === 'down') s.row = 1;
		else if (b === 'left' || b === 'right') { const d = b === 'left' ? -1 : 1; if (s.row) s.i = Math.min(l.length - 1, Math.max(0, Math.min(s.i, l.length - 1) + d)); else s.top = Math.min(f.length - 1, Math.max(0, s.top + d)); }
		else if (s.row) gameKey(b, l[Math.min(s.i, l.length - 1)]);
		else { const it = f[Math.min(s.top, f.length - 1)]; if (it.g) gameKey(b, it.g); else if (it.disc) discKey(b); else if (b === 'x') s.page = 'set'; }
	},
	wall(D) {
		D.rect(0, 0, W, H, '#a5c6c8');
		D.gradV(0, 0, W, H, 'rgba(255,255,255,.16)', 'rgba(18,60,72,.14)');
		for (const [x, w] of [[760, 330], [1130, 330]]) D.poly([[x, 0], [x + w, 0], [x + w - 420, H], [x - 420, H]], 'rgba(255,250,226,.2)');
	},
	board(D, y, h = 26) {
		D.rect(0, y - 8, W, 8, '#f3e2c4');
		D.rect(0, y, W, h, '#dcbb8b');
		D.rect(0, y + h - 4, W, 4, '#b98f5c');
		D.gradV(0, y + h, W, 54, 'rgba(18,48,58,.32)', 'rgba(18,48,58,0)');
	},
	draw(D) {
		const s = this.s, T = this.T, l = this.list(), f = this.front();
		if (s.page === 'set') { D.rect(0, 0, W, H, T.ground); D.text('Settings for all games', 96, 128, 56, T.ink, { w: 700 }); drawSettings(D, T, 96, 190, W - 192, 744, s.set, null, 'shelf'); D.hints([...settingsHints(), ['o', 'Back to the shelf']], 96, 1012, T.ink, T.ground); return; }
		this.wall(D);
		const it = s.row ? { g: l[Math.min(s.i, l.length - 1)] } : f[Math.min(s.top, f.length - 1)];
		const title = it.g ? it.g.t : it.disc ? (S.drive ? S.drive.t : 'Disc drive') : 'Settings';
		const sub = it.g ? playLine(it.g) : it.disc ? discLine() : 'For all games: speed, picture, patches';
		D.text(title, 96, 116, 68, T.ink, { w: 700, max: 1420 });
		D.text(sub, 96, 162, 32, '#24454f', { w: 500 });
		D.text(clock(), W - 96, 110, 48, T.ink, { w: 600, al: 'right' });

		// Upper board: recently played, the disc and the settings, face out.
		this.board(D, 486);
		let x = 100;
		f.forEach((e, i) => {
			const on = !s.row && i === Math.min(s.top, f.length - 1), up = ease('shelf.t' + i, on ? 1 : 0, 18), w = 196, h = 280, y = 478 - h - up * 14, k = 1 + up * 0.05;
			const bx = x - w * (k - 1) / 2, by = y - h * (k - 1), bw = w * k, bh = h * k;
			if (e.g) { D.shadow(bx + 10, by + 8, bw, bh, 0.42, 18); if (on) D.rect(bx - 7, by - 7, bw + 14, bh + 14, '#fff', 6); D.image(Art.get('c', e.g), bx, by, bw, bh, { r: 3 }); if (e.g.fav) icon(D, 'heart', bx + bw - 24, by + 26, 15, '#e0344e', '#fff'); }
			else if (e.disc) { const r = 118 * k; D.shadow(x + 6, 478 - r * 2 - up * 14 + 8, r * 2, r * 2, 0.3, 24); if (on) D.circle(x + 118, 478 - r - up * 14, r + 8, '#fff'); if (S.drive) { D.disc(x + 118, 478 - r - up * 14, r, S.copy ? now() / 500 : 0.4, S.drive.ink); if (S.copy) { Anim.live = true; D.arc(x + 118, 478 - r - up * 14, r + 4, -1.57, -1.57 + 6.28 * copyDone(), T.ink, 9); } } else { D.circle(x + 118, 478 - r - up * 14, r, '#8fb3b6'); D.text('No disc', x + 118, 478 - r - up * 14 + 10, 32, T.ink, { al: 'center', w: 600 }); } x += 40; }
			else { const gy = 478 - 176 * k - up * 14; D.shadow(x + 8, gy + 8, 150, 176, 0.4, 16); if (on) D.rect(x - 7, gy - 7, 150 * k + 14, 176 * k + 14, '#fff', 14); D.rect(x, gy, 150 * k, 176 * k, '#2b4750', 10); D.rect(x + 14, gy + 14, 122 * k, 96 * k, '#dfeceb', 6); icon(D, 'gear', x + 75 * k, gy + 62 * k, 30, '#2b4750', '#dfeceb'); D.text('Settings', x + 75 * k, gy + 150 * k, 28, '#fff', { al: 'center', w: 600 }); }
			x += w + 18;
		});

		// Lower board: all games, spines out; the selected one turns its front to you.
		const top = 588, sh = 330, step = 48, open = ease('shelf.open', s.row ? 1 : 0, 16), wide = 231;
		this.board(D, top + sh + 8, 40);
		const at = ease('shelf.i', Math.min(s.i, l.length - 1), 16), room = W - 200, span = l.length * step + open * wide;
		const scroll = Math.max(0, Math.min(at * step - room * 0.42, span - room));
		let last = '';
		D.clip(0, 520, W, 470, () => l.forEach((g, i) => {
			const near = Math.max(0, 1 - Math.abs(i - at)), before = Math.min(1, Math.max(0, i - at)), sx = 100 + i * step - scroll + open * (before * wide);
			const letter = letterOf(g), fresh = letter !== last;
			last = letter;
			if (sx < -300 || sx > W + 60) return;
			if (fresh) D.text(letter, sx + 4, top + sh + 38, 28, '#5b3c17', { w: 700 });
			if (near * open > 0.02) {
				const w = 44 + near * open * (wide - 14), lift = near * open * 14;
				D.shadow(sx + 8, top - lift + 6, w, sh, 0.5, 20);
				D.rect(sx - 5, top - lift - 5, w + 10, sh + 10, '#fff', 4);
				D.image(Art.get('c', g), sx, top - lift, w, sh, { r: 2 });
				return;
			}
			const h = sh - hash(g.t) % 3 * 5, y = top + sh - h;
			D.rect(sx, y, 44, h, g.ink, 2);
			D.rect(sx, y, 44, 34, mix(g.ink, '#ffffff', 0.24), 2);
			D.rect(sx + 1, y, 3, h, 'rgba(255,255,255,.3)');
			D.rect(sx + 39, y, 5, h, 'rgba(0,0,0,.28)');
			if (g.fav) icon(D, 'heart', sx + 21, y + 18, 8, '#fff', '#fff');
			D.text(g.t, sx + 14, y + 48, 26, '#fff', { w: 600, turn: Math.PI / 2, max: h - 62 });
		}));
		const hints = it.g ? [['x', playHint(it.g)], ...(it.g.saves.length ? [['t', 'Start over']] : []), ['s', it.g.fav ? 'Remove favorite' : 'Favorite'], ['op', 'Settings for this game']] : it.disc ? discHints() : [['x', 'Open']];
		D.hints([...hints, ['l2', ''], ['r2', 'Next letter'], ['r1', s.fav ? 'All games' : 'Only favorites']], 96, 1030, T.ink, '#dbe9e8');
	},
	// Paused: a board slides in under the game, the save slots stand on it.
	pauseDraw(D) {
		const p = S.pause, g = S.game, T = this.T, e = ease('shelf.pause', 1, 13), y0 = H - 470 * e, r = PAUSE[p.i];
		drawGame(D);
		D.clip(0, y0, W, 470, () => {
			D.rect(0, y0, W, 470, '#a5c6c8');
			D.poly([[900, y0], [1300, y0], [1120, H], [720, H]], 'rgba(255,250,226,.22)');
		});
		D.gradV(0, y0 - 40, W, 40, 'rgba(0,0,0,0)', 'rgba(0,0,0,.4)');
		D.text(r.n, 96, y0 + 76, 54, T.ink, { w: 700 });
		const slots = r.k === 'save' || r.k === 'load', v = pauseValue(r.k);
		if (v) { D.button('ud', 116 + D.width(r.n, 54, 700) + 24, y0 + 58, T.ink, '#dbe9e8'); D.text(v, 96 + D.width(r.n, 54, 700) + 150, y0 + 72, 36, '#24454f', { w: 600 }); }
		if (slots) for (let i = 1; i <= 5; i++) { const x = W - 96 - (6 - i) * 104, on = p[r.k] === i, has = slotOf(g, i); D.rect(x, y0 + 30, 88, 74, on ? '#fff' : '#8fb3b6', 8); D.rect(x + 7, y0 + 37, 74, 38, has ? '#2b4750' : '#bcd2d3', 4); D.text(i, x + 44, y0 + 98, 24, T.ink, { al: 'center', w: 700 }); }
		this.board(D, y0 + 348);
		PAUSE.forEach((q, i) => {
			const x = 96 + i * 193, on = i === p.i, up = ease('shelf.p' + i, on ? 1 : 0, 18), h = 190, y = y0 + 340 - h - up * 14;
			D.shadow(x + 6, y + 6, 172, h, 0.4, 16);
			if (on) D.rect(x - 7, y - 7, 186, h + 14, '#fff', 8);
			D.rect(x, y, 172, h, i > 6 ? '#7c3a34' : '#2b4750', 4);
			D.rect(x, y, 172, 26, 'rgba(255,255,255,.18)', 4);
			icon(D, PAUSE_ICON[q.k], x + 86, y + 84, 32, '#fff', i > 6 ? '#7c3a34' : '#2b4750');
			D.text(q.n, x + 86, y + 162, 26, '#fff', { al: 'center', w: 600, max: 160 });
		});
		D.hints([['lr', 'Choose'], ['x', r.n], ['o', 'Resume']], 96, y0 + 428, T.ink, '#dbe9e8');
	},
	pauseKey(b) { pauseKey(b, true); },
});
