// SPDX-License-Identifier: GPL-3.0+
// (AI-assisted) Concept 5, Four buttons: the start screen is the controller. Every choice is the button you press.
'use strict';
const FIELDS = {
	t: { c: '#0d7d66', deep: '#0a5f4e', p: [[0, 0], [W, 0], [W / 2, H / 2]], n: 'All games' }, o: { c: '#cf3547', deep: '#a12636', p: [[W, 0], [W, H], [W / 2, H / 2]], n: 'Disc' },
	x: { c: '#2a62cf', deep: '#1f4ba2', p: [[W, H], [0, H], [W / 2, H / 2]], n: 'Continue' }, s: { c: '#b0468f', deep: '#8a3470', p: [[0, H], [0, 0], [W / 2, H / 2]], n: 'Favorites' } };
Concepts.push({
	id: 'buttons', name: 'Four buttons', fonts: ['Fredoka', [500, 600]],
	line: 'The start screen is your controller: press the button you see.',
	from: 'The four big choices on PCSX2\'s TV start screen, and the Wii\'s friendly channels',
	good: 'Nothing to learn, and one press to continue your last game.',
	bad: 'One extra step to your library, and ○ means Disc here instead of back.',
	T: { ground: '#222a38', panel: '#323c4e', ink: '#ffffff', mute: '#c2cbd9', acc: '#ffffff', onAcc: '#222a38', own: '#ffd166', r: 20 },
	s: { page: '', i: { t: 0, s: 0 }, set: 1, back: '' },
	list() { return this.s.page === 's' ? favorites() : Lib.all; },
	open(k) { this.s.page = k; Anim.v['four.open'] = 0; delete Anim.v['four.row']; },
	key(b) {
		const s = this.s;
		if (!s.page) {
			const k = { up: 't', right: 'o', down: 'x', left: 's' }[b] || b;
			if (k === 'x') { if (Lib.recent[0]) play(Lib.recent[0]); else this.open('t'); } else if (FIELDS[k]) this.open(k); else if (b === 'op') this.open('set'); else if (b === 'tp') S.over = 'exit';
			return;
		}
		if (s.page === 'set') { const i = settingsKey(b, s.set); if (i >= 0) s.set = i; else if (b === 'o' || b === 'op') s.page = ''; return; }
		if (b === 'o') { s.page = ''; return; }
		if (s.page === 'o') { discKey(b); return; }
		const l = this.list(), k = s.page, i = Math.min(s.i[k], Math.max(0, l.length - 1)), go = j => { if (j >= 0) s.i[k] = Math.min(l.length - 1, j); };
		if (b === 'left') go(i - 1); else if (b === 'right') go(i + 1); else if (b === 'up') go(i - 7); else if (b === 'down') { if (Math.floor(i / 7) < Math.floor((l.length - 1) / 7)) go(i + 7); }
		else if (b === 'l2' || b === 'r2') go(jump(l, i, b === 'r2' ? 1 : -1)); else gameKey(b, l[i]);
	},
	cross(D, fields, a = 1) {
		for (const k of 'tosx') D.poly(fields[k].p, a < 1 ? hex(fields[k].c, a) : fields[k].c);
		D.line(0, 0, W, H, '#222a38', 14); D.line(W, 0, 0, H, '#222a38', 14);
	},
	badge(D, k, x, y, r) { D.circle(x, y, r, '#fff'); D.shape(k, x, k === 't' ? y - r * 0.06 : y, r * 0.5, FIELDS[k].c, r * 0.15); },
	home(D) {
		const g = Lib.recent[0], fav = favorites(), t = this.T;
		this.cross(D, FIELDS);
		this.badge(D, 't', W / 2 - 192, 118, 56);
		D.text('All games', W / 2 - 112, 142, 68, '#fff', { w: 600 });
		D.text(`${Lib.all.length} games`, W / 2 - 110, 188, 30, '#d8f3ec');
		Lib.recent.slice(0, 5).forEach((q, i) => D.image(Art.get('c', q), W / 2 - 228 + i * 94, 222, 80, 114, { r: 6 }));
		this.badge(D, 's', 148, 392, 56);
		D.text('Favorites', 84, 520, 60, '#fff', { w: 600 });
		D.text(fav.length ? `${fav.length} games` : 'Press □ on a game to add one', 86, 564, 30, '#fbe1f3', { max: 420 });
		fav.slice(0, 3).forEach((q, i) => D.image(Art.get('c', q), 86 + i * 112, 600, 98, 140, { r: 6 }));
		this.badge(D, 'o', W - 148, 392, 56);
		D.text('Disc', W - 86, 520, 60, '#fff', { w: 600, al: 'right' });
		D.text(S.drive ? S.drive.t : 'No disc in the drive', W - 86, 564, 30, '#ffe3e6', { al: 'right', max: 420 });
		if (S.drive) D.disc(W - 170, 682, 84, 0.4, S.drive.ink); else D.ring(W - 170, 682, 82, 'rgba(255,255,255,.6)', 5);
		if (g) {
			D.image(Art.get('c', g), 610, 802, 168, 240, { r: 8 });
			this.badge(D, 'x', 860, 850, 44);
			D.text(playHint(g), 922, 872, 60, '#fff', { w: 600 });
			D.text(g.t, 814, 948, 36, '#fff', { w: 600, max: 600 });
			D.text(g.saves.length ? `Slot ${g.saves[0].slot}, ${g.saves[0].when}` : playLine(g), 814, 994, 30, '#dbe7ff', { max: 640 });
		}
		D.circle(W / 2, H / 2, 142, t.ground);
		D.text(clock(), W / 2, H / 2 - 6, 60, '#fff', { w: 600, al: 'center' });
		D.rect(W / 2 - 66, H / 2 + 22, 132, 38, '#fff', 10);
		D.text('OPTIONS', W / 2, H / 2 + 50, 24, t.ground, { w: 600, al: 'center' });
		D.text('Settings', W / 2, H / 2 + 92, 26, '#fff', { al: 'center' });
	},
	draw(D) {
		const s = this.s, T = this.T, open = s.page ? ease('four.open', 1, 11) : 1;
		if (!s.page || open < 1) this.home(D);
		if (!s.page) return;
		const f = FIELDS[s.page], ground = f ? f.c : T.ground;
		if (open < 1) {
			// The chosen field grows over the screen.
			const P = f ? f.p : [[W / 2, H / 2 - 142], [W / 2 + 142, H / 2 + 100], [W / 2 - 142, H / 2 + 100]], mx = W / 2, my = H / 2, k = 1 + open * 2.4;
			const c = f ? [(P[0][0] + P[1][0]) / 2, (P[0][1] + P[1][1]) / 2] : [mx, my];
			D.poly(P.map(([x, y]) => [c[0] + (x - c[0]) * k + (f ? 0 : (x - mx) * open * 12), c[1] + (y - c[1]) * k + (f ? 0 : (y - my) * open * 12)]), ground);
			if (open < 0.75) return;
		}
		D.alpha(Math.max(0, open * 4 - 3), () => {
			D.rect(0, 0, W, H, ground);
			if (s.page === 'set') { D.text('Settings for all games', 96, 122, 56, '#fff', { w: 600 }); drawSettings(D, T, 96, 180, W - 192, 744, s.set, null, 'four'); D.hints([...settingsHints(), ['o', 'Back']], 96, 1012, '#fff', T.ground); return; }
			this.badge(D, s.page, 136, 106, 40);
			if (s.page === 'o') {
				D.text(S.drive ? S.drive.t : 'No disc in the drive', 200, 126, 56, '#fff', { w: 600, max: 1500 });
				if (S.drive) { D.disc(W / 2, 540, 300, S.copy ? now() / 500 : 0.4, S.drive.ink); if (S.copy) { Anim.live = true; D.arc(W / 2, 540, 322, -1.57, -1.57 + 6.28 * copyDone(), '#fff', 16); } } else D.ring(W / 2, 540, 298, 'rgba(255,255,255,.6)', 6);
				D.text(discLine(), W / 2, 926, 34, '#fff', { al: 'center' });
				D.hints([...discHints(), ['o', 'Back']], 96, 1012, '#fff', f.deep);
				return;
			}
			const l = this.list(), i = Math.min(s.i[s.page], Math.max(0, l.length - 1)), g = l[i];
			if (!g) { D.text('No favorites yet', 200, 126, 56, '#fff', { w: 600 }); D.text('Open All games and press □ on a game to keep it here.', 200, 200, 32, '#fff'); D.hints([['o', 'Back']], 96, 1012, '#fff', f.deep); return; }
			const rows = Math.ceil(l.length / 7), top = ease('four.row', Math.min(Math.max(0, rows - 2), Math.max(0, Math.floor(i / 7) - 0)), 13), cw = 212, ch = 303;
			D.clip(0, 218, W, 740, () => l.forEach((q, j) => {
				const y = 244 + (Math.floor(j / 7) - top) * 352, x = 96 + (j % 7) * 252.6;
				if (y > 960 || y < -120) return;
				const on = ease('four.g' + s.page + j, j === i ? 1 : 0, 20), k = 1 + on * 0.07, px = x - cw * (k - 1) / 2, py = y - ch * (k - 1) / 2;
				if (on > 0.02) { D.shadow(px, py + 8, cw * k, ch * k, 0.5 * on, 30); D.rect(px - 9 * on, py - 9 * on, cw * k + 18 * on, ch * k + 18 * on, '#fff', 16); }
				D.image(Art.get('c', q), px, py, cw * k, ch * k, { r: 10 });
				if (q.fav) { D.circle(px + cw * k - 28, py + 28, 20, '#fff'); icon(D, 'heart', px + cw * k - 28, py + 29, 11, '#cf3547', '#fff'); }
			}));
			D.rect(0, 0, W, 218, ground);
			this.badge(D, s.page, 136, 106, 40);
			D.text(g.t, 200, 116, 56, '#fff', { w: 600, max: 1340 });
			D.text(playLine(g), 202, 164, 30, '#fff', {});
			D.text(`${i + 1} of ${l.length}`, W - 96, 116, 30, '#fff', { al: 'right' });
			D.hints([['x', playHint(g)], ...(g.saves.length ? [['t', 'Start over']] : []), ['s', g.fav ? 'Remove favorite' : 'Favorite'], ['op', 'Settings for this game'], ['l2', ''], ['r2', 'Next letter'], ['o', 'Back']], 96, 1012, '#fff', f.deep);
		});
	},
	// Paused: the same four fields, now over the game.
	PF: { t: ['Load state', 'load'], s: ['Save state', 'save'], x: ['Resume', ''], o: ['Back to the menu', ''] },
	pauseDraw(D) {
		const p = S.pause, g = S.game, e = ease('four.pause', 1, 12), pick = p.pick;
		drawGame(D);
		D.alpha(e, () => {
			this.cross(D, FIELDS, 0.88);
			this.badge(D, 't', W / 2, 106, 52); D.text('Load state', W / 2, 224, 56, '#fff', { w: 600, al: 'center' });
			D.text(g.saves.length ? `Newest: slot ${g.saves[0].slot}, ${g.saves[0].when}` : 'Nothing saved yet', W / 2, 270, 30, '#fff', { al: 'center' });
			this.badge(D, 's', 160, 440, 52); D.text('Save state', 96, 570, 56, '#fff', { w: 600 }); D.text('Choose one of 5 slots', 98, 616, 30, '#fff');
			this.badge(D, 'o', W - 160, 440, 52); D.text(p.sure === 'menu' ? 'Press ○ again' : 'Back to the menu', W - 96, 570, 50, '#fff', { w: 600, al: 'right' }); D.text('Unsaved progress is lost', W - 96, 616, 30, '#fff', { al: 'right' });
			this.badge(D, 'x', W / 2, 850, 60); D.text('Resume', W / 2, 984, 60, '#fff', { w: 600, al: 'center' }); D.text(g.t, W / 2, 1030, 30, '#fff', { al: 'center', max: 900 });
			D.circle(W / 2, H / 2, 142, '#222a38'); D.text('Paused', W / 2, H / 2 - 8, 46, '#fff', { w: 600, al: 'center' }); D.rect(W / 2 - 66, H / 2 + 20, 132, 38, '#fff', 10); D.text('OPTIONS', W / 2, H / 2 + 48, 24, '#222a38', { w: 600, al: 'center' }); D.text('Settings', W / 2, H / 2 + 92, 26, '#fff', { al: 'center' });
			if (!pick) return;
			D.rect(0, 0, W, H, 'rgba(20,26,38,.72)');
			D.rect(150, 300, W - 300, 480, FIELDS[pick === 'save' ? 's' : 't'].c, 36);
			D.text(pick === 'save' ? 'Save in which slot?' : 'Load which slot?', 210, 396, 56, '#fff', { w: 600 });
			for (let i = 1; i <= 5; i++) {
				const x = 210 + (i - 1) * 306, on = p[pick] === i, has = slotOf(g, i);
				if (on) D.rect(x - 10, 430, 296, 296, '#fff', 24);
				D.rect(x, 440, 276, 200, 'rgba(0,0,0,.28)', 16);
				if (has) D.image(i % 2 ? Art.get('z', g) || shot(g) : shot(g), x, 440, 276, 200, { r: 16 });
				D.text(`Slot ${i}`, x + 138, 676, 30, on ? '#222a38' : '#fff', { w: 600, al: 'center' });
				D.text(has ? has.when : 'Empty', x + 138, 710, 25, on ? '#46536a' : '#fff', { al: 'center', max: 270 });
			}
			D.hints([['x', pick === 'save' ? 'Save here' : 'Load this one'], ['o', 'Back']], 210, 836, '#fff', '#222a38');
		});
	},
	pauseKey(b) {
		const p = S.pause;
		if (p.pick) {
			if (b === 'left') p[p.pick] = Math.max(1, p[p.pick] - 1); else if (b === 'right') p[p.pick] = Math.min(5, p[p.pick] + 1);
			else if (b === 'x') { const k = p.pick; if (k === 'save') { saveState(); p.pick = ''; } else { loadState(); if (!S.over) p.pick = ''; } } else if (b === 'o') p.pick = '';
			return;
		}
		b = { up: 't', right: 'o', down: 'x', left: 's' }[b] || b;
		if (b !== 'o') p.sure = '';
		if (b === 'x') S.over = null; else if (b === 's') p.pick = 'save'; else if (b === 't') p.pick = 'load'; else if (b === 'op') pauseDo('settings'); else if (b === 'o') pauseDo('menu');
	},
});
