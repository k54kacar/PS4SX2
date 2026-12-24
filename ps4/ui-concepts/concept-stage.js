// SPDX-License-Identifier: GPL-3.0+
// (AI-assisted) Concept 1, Stage: PS5SX2's cover flow, on the artwork of the game you have selected.
'use strict';
const Concepts = [];
Concepts.push({
	id: 'stage', name: 'Stage', fonts: ['Figtree', [500, 600, 700]],
	line: 'One game at a time, large, on its own artwork.',
	from: 'PS5SX2: the cover flow and the pause menu with the game as a card',
	good: 'Looks best on a TV and shows off the artwork you already have.',
	bad: 'You see 9 games at once, so a long list takes more presses.',
	T: { ground: '#141821', panel: '#262c39', ink: '#ffffff', mute: '#b4bdcb', acc: '#ffffff', onAcc: '#141821', own: '#ffd166', r: 10 },
	tabs: ['Recent', 'All games', 'Favorites', 'Disc', 'Settings'],
	s: { tab: 0, i: [0, 0, 0], set: 1, old: null, now: null },
	list() { return [Lib.recent, Lib.all, favorites()][this.s.tab]; },
	game() { const l = this.list(); return l && l[Math.min(this.s.i[this.s.tab], l.length - 1)]; },
	key(b) {
		const s = this.s;
		if (b === 'l1' || b === 'r1') { s.tab = (s.tab + (b === 'r1' ? 1 : 4)) % 5; delete Anim.v['stage.i']; return; }
		if (s.tab === 4) { const i = settingsKey(b, s.set); if (i >= 0) s.set = i; else if (b === 'o') s.tab = 0; return; }
		if (b === 'o') { if (s.tab) { s.tab = 0; delete Anim.v['stage.i']; } else S.over = 'exit'; return; }
		if (s.tab === 3) { discKey(b); return; }
		const l = this.list(), i = Math.min(s.i[s.tab], l.length - 1);
		if (b === 'left') s.i[s.tab] = Math.max(0, i - 1); else if (b === 'right') s.i[s.tab] = Math.min(l.length - 1, i + 1);
		else if (b === 'l2' || b === 'r2') { s.i[s.tab] = jump(l, i, b === 'r2' ? 1 : -1); if (Math.abs(s.i[s.tab] - i) > 12) Anim.v['stage.i'] = s.i[s.tab] + (s.i[s.tab] > i ? -4 : 4); }
		else gameKey(b, l[i]);
	},
	back(D, g, dim = 0.3) {
		const s = this.s;
		if (g !== s.now) { s.old = s.now; s.now = g; Anim.v['stage.fade'] = s.old ? 0 : 1; }
		const f = ease('stage.fade', 1, 7);
		D.rect(0, 0, W, H, '#141821');
		if (f < 1 && s.old) D.image(Art.get('b', s.old), 0, 0, W, H);
		if (g) D.image(Art.get('b', g), 0, 0, W, H, { a: f });
		D.rect(0, 0, W, H, `rgba(12,15,24,${dim})`);
		D.gradV(0, 0, W, 220, 'rgba(12,15,24,.8)', 'rgba(12,15,24,0)');
		D.gradV(0, 540, W, 300, 'rgba(12,15,24,0)', 'rgba(12,15,24,.93)');
		D.rect(0, 840, W, 240, 'rgba(12,15,24,.93)');
	},
	draw(D) {
		const s = this.s, T = this.T, g = s.tab < 3 ? this.game() : s.tab === 3 ? S.drive : null;
		if (s.tab === 4) D.rect(0, 0, W, H, T.ground); else this.back(D, g);
		let x = 96;
		D.button('l1', x + 20, 82, '#ffffff', '#141821'); x += 76;
		this.tabs.forEach((t, i) => { const on = i === s.tab, w = D.width(t, 32, 700); D.text(t, x, 93, 32, on ? '#fff' : '#c6cedb', { w: on ? 700 : 500 }); if (on) D.rect(x, 110, w, 5, '#fff', 2); x += w + 44; });
		D.button('r1', x + 8, 82, '#ffffff', '#141821');
		D.text(clock(), W - 96, 93, 32, '#fff', { al: 'right' });
		if (s.tab === 4) { drawSettings(D, T, 96, 190, W - 192, 744, s.set, null, 'stage'); D.hints([...settingsHints(), ['o', 'Back']], 96, 1012, T.ink, T.ground); return; }
		if (s.tab === 3) {
			if (S.drive) { D.disc(W / 2, 470, 260, S.copy ? now() / 500 : 0.5, S.drive.ink); if (S.copy) Anim.live = true; } else D.ring(W / 2, 470, 258, 'rgba(255,255,255,.45)', 4);
			D.text(S.drive ? S.drive.t : 'No disc in the drive', W / 2, 838, 60, '#fff', { w: 700, al: 'center', max: 1600 });
			D.text(discLine(), W / 2, 890, 30, '#dbe2ec', { al: 'center' });
			if (S.copy) { D.rect(W / 2 - 300, 916, 600, 10, 'rgba(255,255,255,.25)', 5); D.rect(W / 2 - 300, 916, 600 * copyDone(), 10, '#fff', 5); }
			D.hints([...discHints(), ['o', 'Back']], W / 2, 1000, '#fff', '#141821', 'center');
			return;
		}
		const l = this.list();
		if (!l.length) { D.text('No favorites yet', W / 2, 500, 60, '#fff', { w: 700, al: 'center' }); D.text('Press □ on a game to keep it here.', W / 2, 560, 30, '#dbe2ec', { al: 'center' }); return; }
		const at = ease('stage.i', Math.min(s.i[s.tab], l.length - 1), 13), mid = Math.round(at), order = [];
		for (let d = 4; d > 0; d--) order.push(mid - d, mid + d);
		order.push(mid);
		for (const i of order) {
			if (!l[i]) continue;
			const p = i - at, q = Math.min(1, Math.abs(p)), side = Math.sign(p), far = Math.max(0, Math.abs(p) - 1);
			const cx = W / 2 + side * (q * 380 + far * 158), depth = q * 420 + far * 90;
			if (q < 0.5) D.shadow(cx - 189, 200, 378, 540, 0.75 * (1 - q), 46);
			D.turned(Art.get('c', l[i]), cx, 470, 378, 540, side * q * 1.02, depth, q * 0.26 + far * 0.11);
		}
		D.text(g.t, W / 2, 838, 60, '#fff', { w: 700, al: 'center', max: 1600 });
		D.text(playLine(g), W / 2, 890, 30, '#dbe2ec', { al: 'center' });
		if (g.fav && Math.abs(s.i[s.tab] - at) < 0.2) { D.circle(W / 2 + 152, 240, 24, '#fff'); icon(D, 'heart', W / 2 + 152, 241, 14, '#e0344e', '#fff'); }
		D.hints([['x', playHint(g)], ...(g.saves.length ? [['t', 'Start over']] : []), ['s', g.fav ? 'Remove favorite' : 'Favorite'], ['op', 'Settings for this game'], ['l2', ''], ['r2', 'Next letter']], W / 2, 1000, '#fff', '#141821', 'center');
	},
	pauseDraw(D) {
		const p = S.pause, g = S.game, k = PAUSE[p.i].k, slots = k === 'save' || k === 'load', e = ease('stage.pause', 1, 12);
		this.back(D, g, 0.62);
		const cw = 1440 - 560 * e, ch = cw * 0.75, cx = 240 + 700 * e, cy = 130 * e;
		D.shadow(cx, cy, cw, ch, 0.7, 46);
		D.image(shot(g), cx, cy, cw, ch, { r: 14 * e });
		D.alpha(e, () => {
			D.text(g.t, 96, 176, 46, '#fff', { w: 700, max: 780 });
			D.text('Paused', 96, 222, 28, '#c6cedb');
			PAUSE.forEach((r, i) => {
				const y = 262 + i * 76, on = i === p.i;
				if (on) D.rect(80, y, 790, 70, '#fff', 12);
				D.text(r.n, 108, y + 46, 32, on ? '#141821' : '#fff', { w: on ? 700 : 500 });
				const v = pauseValue(r.k);
				if (v) D.text(on ? `◀  ${v}  ▶` : v, 846, y + 45, 27, on ? '#141821' : '#c6cedb', { al: 'right', max: 480 });
			});
			if (slots) for (let i = 1; i <= 5; i++) {
				const x = 940 + (i - 1) * 180, on = p[k] === i, has = slotOf(g, i);
				if (on) D.rect(x - 6, 814, 172, 158, '#fff', 12);
				D.rect(x, 820, 160, 104, '#2b3240', 8);
				if (has) D.image(i % 2 ? Art.get('z', g) || shot(g) : shot(g), x, 820, 160, 104, { r: 8 });
				D.text(has ? `Slot ${i}` : 'Empty', x + 80, 956, 25, on ? '#141821' : '#fff', { al: 'center', w: on ? 700 : 500 });
			}
			D.hints([['x', 'Choose'], ['lr', 'Change'], ['o', 'Resume']], 96, 1020, '#fff', '#141821');
		});
	},
	pauseKey(b) { pauseKey(b, false); },
});
