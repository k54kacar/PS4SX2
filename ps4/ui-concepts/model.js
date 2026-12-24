// SPDX-License-Identifier: GPL-3.0+
// (AI-assisted) Library, settings and app state shared by all concepts.
'use strict';

// Sample library, used when art/library.js (made by tools/make-art.py) is not there.
const SAMPLE = `SCES_533.58|24: The Game
SLES_505.39|007: Agent Under Fire
SLES_535.53|007: From Russia with Love
SLES_533.87|Batman Begins
SLES_510.13|Blade II
SLES_521.18|Castlevania
SLES_515.53|Chaos Legion
SLES_526.30|Conflict: Vietnam
SLES_515.11|Crash Nitro Kart
SCES_511.90|Dark Chronicle
SCES_525.86|Death by Degrees
SLUS_219.78|Dragon Ball Z: Budokai Tenkaichi 4
SLES_523.22|Drakengard
SLES_521.53|Driv3r
SLES_517.55|Finding Nemo
SCES_538.51|Forbidden Siren 2
SCES_555.10|Jak and Daxter: The Lost Frontier
SCES_509.67|Kingdom Hearts
SLES_521.50|Legacy of Kain: Defiance
SLES_522.78|Mafia
SLES_520.23|Manhunt
SLES_503.26|Max Payne
SLES_527.07|Monster Hunter
SLES_527.25|Need for Speed: Underground 2
SLES_508.21|Project Zero
SCES_509.16|Ratchet & Clank
SCES_524.56|Ratchet & Clank 3
SLES_512.22|Rayman 3: Hoodlum Havoc
SLES_515.89|Resident Evil Outbreak
SLES_508.22|Shadow Hearts
SLES_529.50|Shadow of Rome
SCES_533.26|Shadow of the Colossus
SLES_523.79|Shrek 2
SLES_511.56|Silent Hill 2: Director's Cut
SLES_524.45|Silent Hill 4: The Room
SCES_534.09|Sly 3: Honour Among Thieves
SLES_523.72|Spider-Man 2
SLES_531.55|Star Wars: Revenge of the Sith
SCES_532.02|Tekken 5
SLES_522.83|Terminator 3
SLES_509.22|Terminator: Dawn of Fate
SLES_509.88|The Lord of the Rings: The Fellowship of the Ring
SLES_520.17|The Lord of the Rings: The Return of the King
SLES_528.01|The Lord of the Rings: The Third Age
SLES_512.52|The Lord of the Rings: The Two Towers
SLES_505.10|The Mummy Returns
SLES_531.95|The Punisher
SLES_523.41|The X-Files: Resist or Serve
SLES_530.17|TMNT 2: Battle Nexus
SLES_519.08|Van Helsing
SLES_533.74|X-Men Legends II
SLES_512.86|X-Men 2: Wolverine's Revenge`.split('\n').map(row => { const [s, t] = row.split('|'); return { s, t }; });

const INKS = ['#7d2f3a', '#28577e', '#5a4a86', '#8a5a24', '#23675f', '#8b3b62', '#3d4f63', '#6b6a2c', '#a34a2b', '#2f4aa0'];
const hash = s => { let h = 7; for (const c of s) h = (h * 31 + c.charCodeAt(0)) >>> 0; return h; };
const letterOf = g => /[a-z]/i.test(g.t[0]) ? g.t[0].toUpperCase() : '#';

const Lib = { all: [], recent: [], real: false };
function loadLibrary() {
	const source = window.ART_LIBRARY || SAMPLE;
	Lib.real = !!window.ART_LIBRARY;
	Lib.all = source.map(g => ({ ...g, ink: g.ink || INKS[hash(g.t) % INKS.length], lan: hash(g.s + 'n') % 4 !== 0, size: (1.1 + (hash(g.s) % 330) / 100).toFixed(1) + ' GB', saves: [], last: '', fav: false }));
	Lib.all.sort((a, b) => a.t.localeCompare(b.t, 'en', { sensitivity: 'base' }));
	// Sample history: what "last played", saves and favorites would hold.
	const played = [['SLES_511.56', 'Yesterday, 21:14', [[2, 'Yesterday, 21:14'], [1, '19 Dec, 20:02']]], ['SCES_533.58', 'Tuesday, 19:40', [[3, 'Tuesday, 19:38']]],
		['SLES_523.72', 'Monday, 22:05', [[1, 'Monday, 22:04']]], ['SCES_533.26', '18 Dec', []], ['SCES_509.16', '16 Dec', [[1, '16 Dec, 18:20']]], ['SLES_524.45', '14 Dec', []], ['SLES_527.25', '9 Dec', []]];
	Lib.recent = [];
	for (const [s, last, saves] of played) {
		const g = Lib.all.find(x => x.s === s);
		if (g) { g.last = last; g.saves = saves.map(([slot, when]) => ({ slot, when })); Lib.recent.push(g); }
	}
	for (const s of ['SLES_511.56', 'SCES_533.26', 'SCES_509.16', 'SCES_532.02', 'SCES_534.09', 'SLES_527.25', 'SCES_511.90', 'SLES_520.23', 'SCES_509.67']) { const g = Lib.all.find(x => x.s === s); if (g) g.fav = true; }
	S.drive = Lib.all.find(g => g.s === 'SCES_524.56') || Lib.all[0];
}
const favorites = () => Lib.all.filter(g => g.fav);

// Textures: loaded on demand and dropped again, like the launcher should on the PS4.
const Art = {
	keep: { c: 90, b: 4, l: 6, s: 8, z: 8 }, held: new Map(), files: new Map(),
	get(kind, g) {
		if (!g) return null;
		const key = kind + g.s + g.t;
		let e = Art.held.get(key);
		if (e) { Art.held.delete(key); Art.held.set(key, e); return e.ready || (kind === 'c' ? Art.standIn(g) : null); }
		const url = Art.files.get(kind + g.s) || (g.art && g.art.includes(kind) ? `art/${kind}/${g.s}.webp` : '');
		if (!url) return kind === 'c' ? Art.standIn(g) : kind === 'b' ? Art.backdrop(g) : null;
		e = { ready: null };
		Art.held.set(key, e);
		const im = new Image();
		im.onload = () => { e.ready = im; wake(); };
		im.onerror = () => { g.art = (g.art || '').replace(kind, ''); };
		im.src = url;
		const same = [...Art.held.keys()].filter(k => k[0] === kind);
		if (same.length > Art.keep[kind]) Art.held.delete(same[0]);
		return kind === 'c' ? Art.standIn(g) : null;
	},
	// A game without a cover gets a designed one: its own colour, its title, one shape from its name.
	standIn(g) {
		if (g.stand) return g.stand;
		const c = document.createElement('canvas'), h = hash(g.t);
		c.width = 280; c.height = 400;
		const d = c.getContext('2d'), dark = mix(g.ink, '#0c0f16', 0.55), light = mix(g.ink, '#ffffff', 0.35);
		d.fillStyle = g.ink; d.fillRect(0, 0, 280, 400);
		d.fillStyle = dark; d.beginPath();
		if (h % 3 === 0) { d.moveTo(0, 400); d.lineTo(0, 250); d.lineTo(280, 90 + h % 90); d.lineTo(280, 400); }
		else if (h % 3 === 1) d.arc(140 + (h % 80) - 40, 300, 150, 0, 7);
		else { d.moveTo(0, 400); d.lineTo(70, 210); d.lineTo(130, 290); d.lineTo(205, 150); d.lineTo(280, 300); d.lineTo(280, 400); }
		d.fill();
		d.fillStyle = light; d.beginPath(); d.arc(60 + h % 160, 205 + h % 50, 26 + h % 20, 0, 7); d.fill();
		d.fillStyle = '#fff'; d.font = '700 34px Figtree, "Segoe UI", sans-serif';
		let y = 52, row = '';
		for (const word of g.t.split(' ')) { if (row && d.measureText(row + ' ' + word).width > 240) { d.fillText(row, 20, y); y += 38; row = word; } else row = row ? row + ' ' + word : word; }
		d.fillText(row, 20, y);
		return g.stand = c;
	},
	backdrop(g) {
		if (g.back) return g.back;
		const c = document.createElement('canvas');
		c.width = 160; c.height = 90;
		const d = c.getContext('2d'), v = d.createLinearGradient(0, 0, 60, 90);
		v.addColorStop(0, mix(g.ink, '#ffffff', 0.18)); v.addColorStop(1, mix(g.ink, '#0a0d14', 0.7));
		d.fillStyle = v; d.fillRect(0, 0, 160, 90);
		d.fillStyle = hex(mix(g.ink, '#ffffff', 0.4), 0.35);
		d.beginPath(); d.arc(118, 30, 22, 0, 7); d.fill();
		d.fillStyle = hex(mix(g.ink, '#05070c', 0.75), 0.8);
		d.beginPath(); d.moveTo(0, 90); d.lineTo(0, 62); d.lineTo(38, 44); d.lineTo(80, 66); d.lineTo(122, 50); d.lineTo(160, 70); d.lineTo(160, 90); d.fill();
		return g.back = c;
	},
};
const shot = g => Art.get('s', g) || Art.backdrop(g);

// The app's real settings, in the same order of use; the text is shortened to what a player needs to know.
const OPTIONS = [
	{ head: 'Speed' },
	{ k: 'ee', n: 'EE cycle rate', v: ['50%', '60%', '75%', '100% (accurate)', '130%', '180%', '300%'], d: 3, t: 'How much work the emulated PS2 processor does per frame. Lower makes heavy games faster, but some games then run slow or break.' },
	{ k: 'skip', n: 'EE cycle skip', v: ['Off', 'Mild', 'Moderate', 'Maximum'], d: 0, t: 'Stronger than the cycle rate, and more games misbehave with it.' },
	{ k: 'vu1', n: 'VU1 clamping', v: ['None (faster)', 'Normal'], d: 1, t: 'None is faster in games with a lot of 3D geometry, such as God of War II. Some games then show broken shapes.' },
	{ k: 'cdvd', n: 'Fast CDVD', v: ['Off', 'On'], d: 0, t: 'Shorter loading than a real PS2 drive. Some games hang with it.' },
	{ head: 'Picture' },
	{ k: 'res', n: 'Internal resolution', v: ['1x native (480p)', '2x (about 720p)', '3x (about 1080p)'], d: 0, t: 'Sharper 3D for more work on the graphics chip. 3x is experimental and meant for the PS4 Pro.' },
	{ k: 'asp', n: 'Aspect ratio', v: ['Stretch', 'Auto', '4:3', '16:9', '10:7'], d: 1, t: 'The shape of the picture on your TV. Auto follows the game and its widescreen patch.' },
	{ k: 'tv', n: 'TV filter', v: ['Off', 'Scanlines', 'VHS soft', 'VHS', 'CRT'], d: 0, t: 'Makes the picture look like an old TV or tape.' },
	{ k: 'wide', n: 'Widescreen patches', v: ['Off', 'On'], d: 0, t: 'Uses the widescreen patch for every game that has one. Set the aspect ratio to Auto or 16:9.' },
	{ k: 'lace', n: 'No-interlacing patches', v: ['Off', 'On'], d: 0, t: 'A sharper picture with less flicker, for every game that has the patch.' },
	{ k: 'blend', n: 'Blending accuracy', v: ['Minimum', 'Basic', 'Medium', 'High', 'Full', 'Maximum'], d: 1, t: 'Higher fixes some see-through effects. Lower is faster in games such as Spider-Man 2.' },
	{ k: 'pre', n: 'Texture preloading', v: ['None', 'Partial', 'Full'], d: 2, t: 'Full is usually fastest. The others use less graphics memory.' },
	{ k: 'filter', n: 'Texture filtering', v: ['Nearest', 'Bilinear (forced)', 'Bilinear (PS2)', 'Bilinear (not sprites)'], d: 2, t: 'How textures are smoothed. Bilinear (PS2) looks like the console.' },
	{ k: 'mip', n: 'Hardware mipmapping', v: ['Off', 'On'], d: 1, t: 'Off can be faster in some games.' },
	{ k: 'read', n: 'GS readbacks', v: ['Accurate', 'Accurate (full)', 'No readbacks', 'Unsynchronized', 'Disabled'], d: 0, t: 'The last three help a few games that read the picture back often, but can break effects.' },
	{ head: 'System' },
	{ k: 'boot', n: 'Fast boot', v: ['Off', 'On'], d: 1, t: 'Skips the PS2 start-up animation when a game starts.' },
	{ k: 'cover', n: 'Cover style', v: ['Flat', '3D'], d: 0, t: 'Flat front covers, or 3D boxes where they exist.' },
	{ head: 'Experimental' },
	{ k: 'smc', n: 'SMC page protection', v: ['Off', 'On'], d: 1, t: 'A speed-up. Turn it off if a game crashes. Applies when the next game starts.' },
	{ k: 'gst', n: 'GS tuning', v: ['Off', 'On'], d: 1, t: 'Keeps this app\'s faster graphics settings. Applies when the next game starts.' },
	{ k: 'const', n: 'Fast EE constant loads', v: ['Off', 'On'], d: 1, t: 'A speed-up. Turn it off if a game crashes. Applies when the next game starts.' },
	{ k: 'audio', n: 'Fast audio', v: ['Off', 'On'], d: 1, t: 'Leaves more time for the game. Turn it off if sound crackles or goes missing.' },
	{ k: 'clear', n: 'Fast GS memory clears', v: ['Off', 'On'], d: 1, t: 'A speed-up for games such as Guitar Hero III.' },
	{ k: 'vif', n: 'VIF dynarec', v: ['Off', 'On'], d: 1, t: 'Helps games with a lot of 3D geometry. Turn it off if a game shows broken shapes.' },
];

// App state. mode: menu, launch or game. over: null, 'panel' (one game's settings), 'pause' or 'exit'.
const S = { mode: 'menu', over: null, game: null, resume: false, t0: 0, drive: null, copy: 0, cfg: {}, per: {}, set: 1, panel: 1, exit: 1, toast: '', toastAt: 0, letter: '', letterAt: 0, pause: { i: 0, save: 2, load: 2, sure: '' }, hour: null, presses: 0 };

const now = () => performance.now();
const say = s => { S.toast = s; S.toastAt = now(); };
const hourNow = () => S.hour ?? new Date().getHours() + new Date().getMinutes() / 60;
const clock = () => { const d = new Date(); return String(d.getHours()).padStart(2, '0') + ':' + String(d.getMinutes()).padStart(2, '0'); };

// Animation: values glide to their target; when all have arrived, drawing stops.
const Anim = { v: {}, dt: 16, live: false, calm: matchMedia('(prefers-reduced-motion: reduce)').matches };
function ease(key, to, speed = 15) {
	let v = Anim.v[key];
	if (v === undefined || Anim.calm) return Anim.v[key] = to;
	v += (to - v) * (1 - Math.exp(-speed * Anim.dt / 1000));
	if (Math.abs(to - v) < (Math.abs(to) > 20 ? 0.05 : 0.002)) v = to; else Anim.live = true;
	return Anim.v[key] = v;
}

const playHint = g => g && g.saves.length ? 'Continue' : 'Start';
const playLine = g => !g ? '' : g.saves.length ? `Continues from slot ${g.saves[0].slot}, ${g.saves[0].when}` : g.last ? `Last played ${g.last}` : 'Not played yet';
function play(g, resume = true) {
	if (!g) return;
	S.mode = 'launch'; S.over = null; S.game = g; S.resume = resume && g.saves.length > 0; S.t0 = now();
}
function favorite(g) { g.fav = !g.fav; say(g.fav ? `${g.t} is now a favorite` : `${g.t} is no longer a favorite`); }
// L2/R2: first game of the previous or next letter; wraps around.
function jump(list, i, dir) {
	if (!list.length) return 0;
	const here = letterOf(list[i]);
	let j = i;
	if (dir > 0) { while (j < list.length && letterOf(list[j]) === here) j++; if (j >= list.length) j = 0; }
	else {
		while (j >= 0 && letterOf(list[j]) === here) j--;
		if (j < 0) j = list.length - 1;
		const l = letterOf(list[j]);
		while (j > 0 && letterOf(list[j - 1]) === l) j--;
	}
	S.letter = letterOf(list[j]); S.letterAt = now();
	return j;
}
// Buttons that do the same thing on a game in every concept.
function gameKey(b, g) {
	if (!g) return false;
	if (b === 'x') play(g); else if (b === 't') play(g, false); else if (b === 's') favorite(g);
	else if (b === 'op') { S.over = 'panel'; S.panel = 1; S.game = g; } else return false;
	return true;
}
function discKey(b) {
	if (b === 'x' && S.drive) play(S.drive, true);
	else if (b === 's' && S.drive) { if (S.copy) { S.copy = 0; say('Copy cancelled'); } else S.copy = now(); }
	else if (b === 'tp' && S.drive) { S.ejected = S.drive; S.drive = null; S.copy = 0; say('Disc ejected'); }
	else if (b === 't') { S.drive = S.drive || S.ejected; say(S.drive ? `Found ${S.drive.t}` : 'No disc in the drive'); }
	else if (b === 'op' && S.drive) { S.over = 'panel'; S.panel = 1; S.game = S.drive; } else return false;
	return true;
}
const copyDone = () => S.copy ? Math.min(1, (now() - S.copy) / 9000) : 0;
const discLine = () => !S.drive ? 'Insert a PS2 disc, then press △' : S.copy ? `Copying to this PS4, ${Math.round(copyDone() * 100)}%` : 'Ready to play from the disc';
const discHints = () => !S.drive ? [['t', 'Look again']] : S.copy ? [['x', 'Start'], ['s', 'Cancel copy']] : [['x', playHint(S.drive)], ['s', 'Copy to this PS4'], ['op', 'Settings for this game'], ['tp', 'Eject']];

// Settings, for all games or for one.
const settingValue = (o, g) => { const own = g && S.per[g.s] && S.per[g.s][o.k]; return own !== undefined && own !== null && own !== false ? own : S.cfg[o.k] ?? o.d; };
const isOwn = (o, g) => !!(g && S.per[g.s] && o.k in S.per[g.s]);
function setSetting(o, g, i) { if (g) (S.per[g.s] ||= {})[o.k] = i; else S.cfg[o.k] = i; }
function resetSetting(o, g) { if (g) { if (S.per[g.s]) delete S.per[g.s][o.k]; } else delete S.cfg[o.k]; }
// Returns the new row, or -1 when the key was not for the list.
function settingsKey(b, i, g) {
	const o = OPTIONS[i], n = OPTIONS.length;
	if (b === 'up' || b === 'down') {
		const d = b === 'up' ? -1 : 1;
		let j = i + d;
		while (j >= 0 && j < n && OPTIONS[j].head) j += d;
		return j < 0 || j >= n ? i : j;
	}
	if (b === 'left' || b === 'right') { setSetting(o, g, Math.min(o.v.length - 1, Math.max(0, settingValue(o, g) + (b === 'left' ? -1 : 1)))); return i; }
	if (b === 's') { resetSetting(o, g); say(g ? `${o.n} follows the setting for all games` : `${o.n} is back to its default`); return i; }
	if (b === 'l2' || b === 'r2') {
		const heads = OPTIONS.flatMap((x, j) => x.head ? [j + 1] : []), at = heads.filter(h => h <= i).length - 1;
		return heads[Math.min(heads.length - 1, Math.max(0, at + (b === 'l2' ? -1 : 1)))];
	}
	return -1;
}

// Pause menu rows; every concept draws them in its own way.
const PAUSE = [
	{ k: 'resume', n: 'Resume' }, { k: 'save', n: 'Save state' }, { k: 'load', n: 'Load state' }, { k: 'res', n: 'Resolution' }, { k: 'asp', n: 'Aspect ratio' },
	{ k: 'fps', n: 'Speed display' }, { k: 'settings', n: 'Game settings' }, { k: 'menu', n: 'Main menu' }, { k: 'close', n: 'Close PS4SX2' }];
const slotOf = (g, n) => g.saves.find(s => s.slot === n);
function pauseValue(k) {
	const p = S.pause, g = S.game;
	if (k === 'save' || k === 'load') { const s = slotOf(g, p[k]); return `Slot ${p[k]}, ${s ? s.when : 'empty'}`; }
	if (k === 'fps') return S.fps ? 'On' : 'Off';
	const o = OPTIONS.find(x => x.k === k);
	return o ? o.v[settingValue(o, g)] : '';
}
function saveState() { const p = S.pause, g = S.game, when = 'Today, ' + clock(); g.saves = [{ slot: p.save, when }, ...g.saves.filter(s => s.slot !== p.save)]; g.last = when; p.load = p.save; say(`Saved to slot ${p.save}`); }
function loadState() { const p = S.pause; if (slotOf(S.game, p.load)) { S.over = null; say(`Loaded slot ${p.load}`); } else say(`Slot ${p.load} is empty`); }
function pauseChange(k, d) {
	const p = S.pause;
	if (k === 'save' || k === 'load') p[k] = (p[k] - 1 + d + 5) % 5 + 1;
	else if (k === 'fps') S.fps = !S.fps;
	else { const o = OPTIONS.find(x => x.k === k); if (o) setSetting(o, S.game, Math.min(o.v.length - 1, Math.max(0, settingValue(o, S.game) + d))); }
}
function pauseDo(k) {
	const p = S.pause;
	if (k === 'resume') S.over = null; else if (k === 'save') saveState(); else if (k === 'load') loadState();
	else if (k === 'settings') { S.over = 'panel'; S.panel = 1; }
	else if (k === 'menu' || k === 'close') {
		if (p.sure !== k) { p.sure = k; say(k === 'menu' ? 'Press again to leave the game. Unsaved progress is lost.' : 'Press again to close PS4SX2. Unsaved progress is lost.'); return; }
		p.sure = ''; S.over = null; S.mode = 'menu'; if (k === 'close') S.over = 'exit';
	} else pauseChange(k, 1);
}
// across: actions side by side (left/right picks one, up/down changes its value).
function pauseKey(b, across) {
	const p = S.pause, [prev, next, less, more] = across ? ['left', 'right', 'down', 'up'] : ['up', 'down', 'left', 'right'];
	if (b === prev) p.i = Math.max(0, p.i - 1); else if (b === next) p.i = Math.min(PAUSE.length - 1, p.i + 1);
	else if (b === less) pauseChange(PAUSE[p.i].k, -1); else if (b === more) pauseChange(PAUSE[p.i].k, 1);
	else if (b === 'x') return pauseDo(PAUSE[p.i].k); else if (b === 'o' || b === 'op') S.over = null;
	p.sure = '';
}
