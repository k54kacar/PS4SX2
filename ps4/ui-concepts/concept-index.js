// SPDX-License-Identifier: GPL-3.0+
// (AI-assisted) Concept 4, Index: the list view of PCSX2 and DuckStation, made for a TV and for 200+ games.
'use strict';
Concepts.push({
	id: 'index', name: 'Index', fonts: ['Archivo', [500, 600, 700]],
	line: 'A fast list with a letter rail, and everything about the game beside it.',
	from: 'PCSX2\'s and DuckStation\'s game list, EmulationStation\'s jump to letter',
	good: 'The quickest way through a big library; 12 titles and all details in view.',
	bad: 'The least playful of the five: covers play a smaller part.',
	T: { ground: '#0b45b5', panel: '#08358d', ink: '#ffffff', mute: '#c3d5fb', acc: '#ffffff', onAcc: '#0b3a9c', own: '#ffe08a', r: 4, ownLetters: true },
	tabs: ['Recent', 'All games', 'Favorites', 'On this PS4', 'Disc', 'Settings'],
	s: { tab: 1, i: [0, 0, 0, 0], set: 1, begun: false },
	// Opens on the game you played last, so one press continues it.
	begin() { this.s.i[1] = Math.max(0, Lib.all.indexOf(Lib.recent[0])); },
	list() { const t = this.s.tab; return t === 0 ? Lib.recent : t === 1 ? Lib.all : t === 2 ? favorites() : t === 3 ? Lib.all.filter(g => !g.lan) : []; },
	key(b) {
		const s = this.s, l = this.list(), i = Math.min(s.i[s.tab] || 0, Math.max(0, l.length - 1));
		if (b === 'l1' || b === 'r1') { s.tab = (s.tab + (b === 'r1' ? 1 : 5)) % 6; delete Anim.v['index.scroll']; return; }
		if (s.tab === 5) { const j = settingsKey(b, s.set); if (j >= 0) s.set = j; else if (b === 'o') s.tab = 0; return; }
		if (b === 'o') { if (s.tab) { s.tab = 0; delete Anim.v['index.scroll']; } else S.over = 'exit'; return; }
		if (s.tab === 4) { discKey(b); return; }
		const go = j => { s.i[s.tab] = Math.min(l.length - 1, Math.max(0, j)); };
		if (b === 'up') go(i - 1); else if (b === 'down') go(i + 1); else if (b === 'left') go(i - 12); else if (b === 'right') go(i + 12);
		else if (b === 'l2' || b === 'r2') go(jump(l, i, b === 'r2' ? 1 : -1)); else gameKey(b, l[i]);
	},
	draw(D) {
		const s = this.s, T = this.T, l = this.list();
		D.rect(0, 0, W, H, T.ground);
		D.button('l1', 116, 74, '#fff', T.ground);
		let x = 172;
		this.tabs.forEach((t, i) => {
			const on = i === s.tab, n = i === 1 ? Lib.all.length : i === 2 ? favorites().length : 0, label = n ? `${t} ${n}` : t, w = D.width(label, 30, 700);
			if (on) D.rect(x - 18, 44, w + 36, 60, '#fff', 4);
			D.text(label, x, 85, 30, on ? T.onAcc : '#fff', { w: on ? 700 : 500 });
			x += w + 48;
		});
		D.button('r1', x, 74, '#fff', T.ground);
		D.text(clock(), W - 96, 85, 30, '#fff', { al: 'right', w: 600 });
		if (s.tab === 5) { drawSettings(D, T, 96, 170, W - 192, 806, s.set, null, 'index'); D.hints([...settingsHints(), ['o', 'Back']], 96, 1024, '#fff', T.ground); return; }
		const g = s.tab === 4 ? S.drive : l[Math.min(s.i[s.tab], l.length - 1)];
		if (s.tab === 4) {
			if (S.drive) D.disc(560, 520, 270, S.copy ? now() / 500 : 0.5, S.drive.ink); else D.ring(560, 520, 268, '#7fa6f2', 5);
			if (S.copy) { Anim.live = true; D.arc(560, 520, 288, -1.57, -1.57 + 6.28 * copyDone(), '#fff', 14); }
			D.text(discLine(), 560, 880, 32, '#fff', { al: 'center', w: 600 });
			D.hints(discHints(), 96, 1024, '#fff', T.ground);
		} else if (!l.length) { D.text('No favorites yet', 200, 420, 52, '#fff', { w: 700 }); D.text('Press □ on a game to keep it here.', 200, 474, 30, T.mute); }
		else {
			const i = Math.min(s.i[s.tab], l.length - 1), rows = 12, rh = 68, top = 150;
			const first = ease('index.scroll', Math.min(Math.max(0, l.length - rows), Math.max(0, i - 5)), 20);
			// Letter rail: where you are in the alphabet.
			const have = new Set(l.map(letterOf)), here = letterOf(l[i]), rail = [...new Set(Lib.all.map(letterOf))].sort();
			rail.forEach((c, j) => { const y = top + 14 + j * (rows * rh - 10) / rail.length, on = c === here; if (on) D.rect(84, y - 4, 46, 36, '#fff', 4); D.text(c, 107, y + 23, 25, on ? T.onAcc : have.has(c) ? '#fff' : '#5e8be6', { al: 'center', w: on ? 700 : 500 }); });
			D.clip(150, top, 960, rows * rh, () => l.forEach((q, j) => {
				const y = top + (j - first) * rh;
				if (y < top - rh || y > top + rows * rh) return;
				const on = j === i;
				if (on) D.rect(150, y + 2, 950, rh - 4, '#fff', 4);
				else if (j && letterOf(l[j - 1]) !== letterOf(q) && s.tab) D.rect(174, y, 902, 2, 'rgba(255,255,255,.28)');
				D.text(q.t, 174, y + 45, 33, on ? T.onAcc : '#fff', { w: on ? 700 : 500, max: q.last ? 600 : 800 });
				if (q.last) D.text(q.last.split(',')[0], 1040, y + 44, 26, on ? '#2f5dc0' : T.mute, { al: 'right' });
				if (q.fav) icon(D, 'heart', 1070, y + 34, 13, on ? '#e0344e' : '#fff', '#fff');
			}));
			D.hints([['x', playHint(g)], ...(g.saves.length ? [['t', 'Start over']] : []), ['s', g.fav ? 'Remove favorite' : 'Favorite'], ['op', 'Settings for this game'], ['lr', 'Page'], ['l2', ''], ['r2', 'Letter']], 96, 1024, '#fff', T.ground);
		}
		D.rect(1150, 150, 674, 816, T.panel, 6);
		if (!g) { D.para('Put a PS2 disc in the PS4. The game appears here with its cover and settings.', 1190, 220, 30, '#fff', 594); return; }
		D.image(Art.get('c', g), 1190, 190, 210, 300, { r: 4 });
		const used = D.para(g.t, 1430, 226, 40, '#fff', 364, { w: 700, lh: 1.15, lines: 4 });
		D.para(playLine(g), 1430, 236 + used, 26, T.mute, 364, { lines: 3 });
		const own = Object.keys(S.per[g.s] || {}).length;
		[['Serial', g.s], ['Size', g.size], ['Stored', s.tab === 4 ? 'On the disc' : g.lan ? 'On the network' : 'On this PS4'], ['Save states', g.saves.length ? g.saves.map(q => 'slot ' + q.slot).join(', ') : 'None'], ['Settings', own ? `${own} for this game` : 'Same as all games']]
			.forEach(([k, v], i) => { const y = 546 + i * 42; D.text(k, 1190, y, 26, T.mute); D.text(v, 1400, y, 26, i === 4 && own ? T.own : '#fff', { w: 600, max: 390 }); });
		D.image(shot(g), 1190, 744, 292, 192, { r: 4 });
		D.image(Art.get('z', g) || Art.backdrop(g), 1494, 744, 292, 192, { r: 4 });
	},
	// Paused: the list on the left, the game stays bright so you can judge a changed setting.
	pauseDraw(D) {
		const p = S.pause, g = S.game, T = this.T, e = ease('index.pause', 1, 14), x = -700 * (1 - e);
		drawGame(D);
		D.rect(x, 0, 700, H, T.ground);
		D.text(g.t, x + 64, 112, 40, '#fff', { w: 700, max: 580 });
		D.text('Paused', x + 64, 156, 27, T.mute);
		PAUSE.forEach((q, i) => {
			const y = 200 + i * 84, on = i === p.i, v = pauseValue(q.k);
			if (on) D.rect(x + 40, y, 620, 80, '#fff', 4);
			D.text(q.n, x + 64, y + (v ? 36 : 50), 31, on ? T.onAcc : '#fff', { w: on ? 700 : 500 });
			if (v) D.text(on ? `◀  ${v}  ▶` : v, x + 64, y + 68, 25, on ? '#2f5dc0' : T.mute);
		});
		D.hints([['x', 'Choose'], ['lr', 'Change'], ['o', 'Resume']], x + 64, 1024, '#fff', T.ground);
	},
	pauseKey(b) { pauseKey(b, false); },
});
