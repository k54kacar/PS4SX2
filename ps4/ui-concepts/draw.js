// SPDX-License-Identifier: GPL-3.0+
// (AI-assisted) Drawing layer for the menu concepts. Every call maps to one ImDrawList call that
// GameMenu.cpp already uses or could use (AddRectFilled, AddImageRounded, AddText, AddConvexPolyFilled...),
// so a chosen concept can be ported one to one. No blur, no blend modes, no per-pixel effects.
'use strict';
const W = 1920, H = 1080;

const hex = (h, a) => {
	const n = parseInt(h.slice(1), 16);
	return `rgba(${n >> 16},${(n >> 8) & 255},${n & 255},${a})`;
};
const mix = (a, b, t) => {
	const p = parseInt(a.slice(1), 16), q = parseInt(b.slice(1), 16);
	const c = s => Math.round(((p >> s) & 255) * (1 - t) + ((q >> s) & 255) * t);
	return '#' + ((1 << 24) | (c(16) << 16) | (c(8) << 8) | c(0)).toString(16).slice(1);
};

// One soft shadow texture, stretched as nine slices.
const ShadowTexture = (() => {
	const c = document.createElement('canvas');
	c.width = c.height = 96;
	const g = c.getContext('2d');
	g.shadowColor = '#000';
	g.shadowBlur = 26;
	g.shadowOffsetX = 200;
	g.fillRect(32 - 200, 32, 32, 32);
	return c;
})();

class Draw {
	constructor(context) { this.c = context; this.font = 'sans-serif'; this.reset(); }
	reset() { this.calls = 0; this.textures = new Set(); this.smallest = 999; }

	path(x, y, w, h, r) {
		const c = this.c;
		c.beginPath();
		r = Math.min(r, w / 2, h / 2);
		if (r > 0) c.roundRect(x, y, w, h, r); else c.rect(x, y, w, h);
	}
	rect(x, y, w, h, color, r = 0) { if (w <= 0 || h <= 0) return; this.calls++; this.c.fillStyle = color; this.path(x, y, w, h, r); this.c.fill(); }
	frame(x, y, w, h, color, t = 3, r = 0) { this.calls++; this.c.strokeStyle = color; this.c.lineWidth = t; this.path(x, y, w, h, r); this.c.stroke(); }
	gradV(x, y, w, h, a, b) { this.calls++; const g = this.c.createLinearGradient(0, y, 0, y + h); g.addColorStop(0, a); g.addColorStop(1, b); this.c.fillStyle = g; this.c.fillRect(x, y, w, h); }
	gradH(x, y, w, h, a, b) { this.calls++; const g = this.c.createLinearGradient(x, 0, x + w, 0); g.addColorStop(0, a); g.addColorStop(1, b); this.c.fillStyle = g; this.c.fillRect(x, y, w, h); }
	line(x1, y1, x2, y2, color, t = 2) { this.calls++; const c = this.c; c.strokeStyle = color; c.lineWidth = t; c.beginPath(); c.moveTo(x1, y1); c.lineTo(x2, y2); c.stroke(); }
	circle(x, y, r, color) { this.calls++; const c = this.c; c.fillStyle = color; c.beginPath(); c.arc(x, y, r, 0, 7); c.fill(); }
	ring(x, y, r, color, t = 3) { this.calls++; const c = this.c; c.strokeStyle = color; c.lineWidth = t; c.beginPath(); c.arc(x, y, r, 0, 7); c.stroke(); }
	arc(x, y, r, a, b, color, t) { this.calls++; const c = this.c; c.strokeStyle = color; c.lineWidth = t; c.beginPath(); c.arc(x, y, r, a, b); c.stroke(); }
	poly(points, color) { this.calls++; const c = this.c; c.fillStyle = color; c.beginPath(); points.forEach((p, i) => i ? c.lineTo(p[0], p[1]) : c.moveTo(p[0], p[1])); c.closePath(); c.fill(); }
	outline(points, color, t) { this.calls++; const c = this.c; c.strokeStyle = color; c.lineWidth = t; c.lineJoin = 'round'; c.beginPath(); points.forEach((p, i) => i ? c.lineTo(p[0], p[1]) : c.moveTo(p[0], p[1])); c.closePath(); c.stroke(); c.lineJoin = 'miter'; }

	// Fills the box; the overflow is cropped through the texture coordinates.
	image(texture, x, y, w, h, { a = 1, r = 0, fit = 'cover' } = {}) {
		if (!texture || a <= 0) return;
		this.calls++;
		this.textures.add(texture);
		const c = this.c, tw = texture.width, th = texture.height, k = fit === 'cover' ? Math.max(w / tw, h / th) : Math.min(w / tw, h / th);
		c.save();
		c.globalAlpha *= a;
		if (fit === 'cover') {
			if (r) { this.path(x, y, w, h, r); c.clip(); }
			const sw = w / k, sh = h / k;
			c.drawImage(texture, (tw - sw) / 2, (th - sh) / 2, sw, sh, x, y, w, h);
		} else c.drawImage(texture, x + (w - tw * k) / 2, y + (h - th * k) / 2, tw * k, th * k);
		c.restore();
	}
	// A cover turned around its vertical axis: 12 strips, because AddImageQuad alone would warp the picture.
	turned(texture, cx, cy, w, h, angle, depth, shade) {
		if (!texture) return;
		this.textures.add(texture);
		const c = this.c, n = Math.abs(angle) < 0.01 ? 1 : 12, f = 1500, cos = Math.cos(angle), sin = Math.sin(angle);
		const at = u => { const x = (u - 0.5) * w, k = f / (f + depth + x * sin); return [cx + x * cos * k, k]; };
		const [l, kl] = at(0), [r, kr] = at(1);
		// ImGui draws each strip as a true trapezoid; the canvas needs a clip for the same straight edges.
		c.save();
		c.beginPath(); c.moveTo(l, cy - h * kl / 2); c.lineTo(r, cy - h * kr / 2); c.lineTo(r, cy + h * kr / 2); c.lineTo(l, cy + h * kl / 2); c.clip();
		for (let i = 0; i < n; i++) {
			const [x1, k1] = at(i / n), [x2, k2] = at((i + 1) / n), k = Math.max(k1, k2);
			this.calls++;
			c.drawImage(texture, texture.width * i / n, 0, texture.width / n, texture.height, x1, cy - h * k / 2, x2 - x1 + (i < n - 1 ? 0.7 : 0), h * k);
		}
		c.restore();
		if (shade > 0) {
			this.poly([[l, cy - h * kl / 2], [r, cy - h * kr / 2], [r, cy + h * kr / 2], [l, cy + h * kl / 2]], `rgba(6,8,14,${shade})`);
		}
	}
	shadow(x, y, w, h, a = 0.4, s = 30) {
		this.calls++;
		this.textures.add(ShadowTexture);
		const c = this.c, t = ShadowTexture;
		c.save();
		c.globalAlpha *= a;
		const xs = [x - s, x + s, x + w - s, x + w + s], ys = [y - s, y + s, y + h - s, y + h + s], us = [0, 47, 49, 96];
		for (let i = 0; i < 3; i++) for (let j = 0; j < 3; j++)
			c.drawImage(t, us[i], us[j], us[i + 1] - us[i], us[j + 1] - us[j], xs[i], ys[j], xs[i + 1] - xs[i], ys[j + 1] - ys[j]);
		c.restore();
	}
	style(size, w) { this.c.font = `${w} ${size}px "${this.font}", "Segoe UI", sans-serif`; }
	width(s, size, w = 500) { this.style(size, w); return this.c.measureText(s).width; }
	fit(s, size, w, max) {
		if (this.width(s, size, w) <= max) return s;
		while (s.length > 1 && this.width(s + '…', size, w) > max) s = s.slice(0, -1);
		return s.trimEnd() + '…';
	}
	// y is the baseline.
	text(s, x, y, size, color, { w = 500, al = 'left', max = 0, turn = 0 } = {}) {
		s = String(s);
		if (!s) return 0;
		if (max) s = this.fit(s, size, w, max);
		this.calls++;
		this.smallest = Math.min(this.smallest, size);
		this.style(size, w);
		const c = this.c;
		c.fillStyle = color;
		c.textAlign = al;
		if (turn) { c.save(); c.translate(x, y); c.rotate(turn); c.fillText(s, 0, 0); c.restore(); }
		else c.fillText(s, x, y);
		c.textAlign = 'left';
		return this.width(s, size, w);
	}
	wrap(s, size, w, max) {
		const out = [];
		let row = '';
		for (const word of s.split(' ')) {
			const next = row ? row + ' ' + word : word;
			if (row && this.width(next, size, w) > max) { out.push(row); row = word; } else row = next;
		}
		return row ? [...out, row] : out;
	}
	para(s, x, y, size, color, max, { w = 500, lh = 1.4, lines = 9 } = {}) {
		let rows = this.wrap(s, size, w, max);
		if (rows.length > lines) { rows = rows.slice(0, lines); rows[lines - 1] = this.fit(rows[lines - 1] + ' …', size, w, max); }
		rows.forEach((row, i) => this.text(row, x, y + i * size * lh, size, color, { w }));
		return rows.length * size * lh;
	}
	clip(x, y, w, h, draw) { const c = this.c; c.save(); c.beginPath(); c.rect(x, y, w, h); c.clip(); draw(); c.restore(); }
	alpha(a, draw) { const c = this.c; c.save(); c.globalAlpha *= a; draw(); c.restore(); }

	// PlayStation button shapes from primitives, so they stay sharp at any size.
	shape(kind, x, y, r, color, t = r * 0.28) {
		if (kind === 'x') { const k = r * 0.72; this.line(x - k, y - k, x + k, y + k, color, t); this.line(x + k, y - k, x - k, y + k, color, t); }
		else if (kind === 'o') this.ring(x, y, r * 0.84, color, t);
		else if (kind === 's') this.frame(x - r * 0.72, y - r * 0.72, r * 1.44, r * 1.44, color, t, 1);
		else if (kind === 't') this.outline([[x, y - r * 0.92], [x + r * 0.95, y + r * 0.68], [x - r * 0.95, y + r * 0.68]], color, t);
	}
	button(kind, x, y, ink, ground) {
		if ('xost'.includes(kind)) { this.circle(x, y, 20, ink); this.shape(kind, x, kind === 't' ? y - 1 : y, 10, ground, 3.2); return 20; }
		const label = { l1: 'L1', r1: 'R1', l2: 'L2', r2: 'R2', op: 'OPTIONS', tp: 'TOUCHPAD', lr: '◀ ▶', ud: '▲ ▼' }[kind] || kind;
		const w = Math.max(48, this.width(label, 24, 700) + 24);
		this.rect(x - 20, y - 20, w, 40, ink, 10);
		this.text(label, x - 20 + w / 2, y + 9, 24, ground, { w: 700, al: 'center' });
		return w - 20;
	}
	// Button row: [['x', 'Start'], ...]
	hints(items, x, y, ink, ground, al = 'left') {
		const widths = items.map(([k, s]) => ('xost'.includes(k) ? 40 : Math.max(48, this.width({ l1: 'L1', r1: 'R1', l2: 'L2', r2: 'R2', op: 'OPTIONS', tp: 'TOUCHPAD', lr: '◀ ▶', ud: '▲ ▼' }[k] || k, 24, 700) + 24)) + 12 + (s ? this.width(s, 26, 500) + 38 : 0));
		const total = widths.reduce((a, b) => a + b, 0) - 38;
		if (al === 'center') x -= total / 2; else if (al === 'right') x -= total;
		items.forEach(([k, s], i) => { this.button(k, x + 20, y, ink, ground); if (s) this.text(s, x + widths[i] - 38 - this.width(s, 26, 500), y + 9, 26, ink); x += widths[i]; });
	}
	disc(x, y, r, turn, label) {
		this.circle(x, y, r, '#c9d3de');
		for (let i = 0; i < 4; i++) {
			const a = turn + i * Math.PI / 2, pts = [[x, y]];
			for (let j = 0; j <= 6; j++) pts.push([x + Math.cos(a + j * 0.09) * r, y + Math.sin(a + j * 0.09) * r]);
			this.poly(pts, i % 2 ? 'rgba(120,170,235,.38)' : 'rgba(255,255,255,.62)');
		}
		this.circle(x, y, r * 0.42, label);
		this.ring(x, y, r - 3, 'rgba(255,255,255,.7)', 4);
		this.circle(x, y, r * 0.16, '#e9eef4');
		this.circle(x, y, r * 0.09, '#39424f');
	}
}
