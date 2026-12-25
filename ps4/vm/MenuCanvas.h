// SPDX-License-Identifier: GPL-3.0+
// (AI-assisted) Drawing layer of the menu themes: the C++ side of ps4/ui-concepts/draw.js. Positions are in
// a 1920x1080 picture; text positions are baselines. GS thread only, private to MenuThemes.cpp.
#pragma once

#include "imgui.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

namespace PS4Theme
{
	inline constexpr float W = 1920.0f, H = 1080.0f;
	inline constexpr float Pi = 3.14159265f;

	inline ImU32 Rgb(unsigned hex, float alpha = 1.0f)
	{
		return IM_COL32((hex >> 16) & 255, (hex >> 8) & 255, hex & 255,
			static_cast<int>(std::min(std::max(alpha, 0.0f), 1.0f) * 255.0f + 0.5f));
	}
	inline unsigned Mix(unsigned a, unsigned b, float t)
	{
		const auto channel = [&](int shift) {
			return static_cast<unsigned>(((a >> shift) & 255) * (1.0f - t) + ((b >> shift) & 255) * t + 0.5f) << shift;
		};
		return channel(16) | channel(8) | channel(0);
	}

	enum TextFlags : unsigned
	{
		Plain = 0,
		Bold = 1,
		Center = 2,
		Right = 4,
	};

	enum class Key
	{
		Cross,
		Circle,
		Square,
		Triangle,
		L1,
		R1,
		L2,
		R2,
		Options,
		Touchpad,
		LeftRight,
		Down,
	};
	struct Hint
	{
		Key key;
		const char* text;
	};

	struct Face
	{
		ImFont* regular = nullptr;
		ImFont* bold = nullptr; // null: the regular one, drawn heavier
	};

	// A picture turned around its vertical axis, seen from the front.
	struct Turn
	{
		float cx, cy, w, h, angle, depth;
		ImVec2 At(float u, float v) const
		{
			constexpr float focus = 1500.0f;
			const float x = (u - 0.5f) * w;
			const float k = focus / (focus + depth + x * std::sin(angle));
			return ImVec2(cx + x * std::cos(angle) * k, cy + (v - 0.5f) * h * k);
		}
	};

	class Canvas
	{
	public:
		Canvas(ImDrawList* list, ImVec2 display, Face face, ImTextureData* shadow)
			: m_list(list)
			, m_scale(std::max(0.1f, std::min(display.x / W, display.y / H)))
			, m_origin((display.x - W * m_scale) * 0.5f, (display.y - H * m_scale) * 0.5f)
			, m_face(face)
			, m_shadow(shadow)
		{
		}

		float alpha = 1.0f;

		ImVec2 P(float x, float y) const { return ImVec2(m_origin.x + x * m_scale, m_origin.y + y * m_scale); }
		ImVec2 P(ImVec2 p) const { return P(p.x, p.y); }
		float S(float v) const { return v * m_scale; }
		ImVec2 ToCanvas(ImVec2 p) const { return ImVec2((p.x - m_origin.x) / m_scale, (p.y - m_origin.y) / m_scale); }
		ImDrawList* List() { return m_list; }

		ImU32 C(ImU32 color) const
		{
			if (alpha >= 1.0f)
				return color;
			const unsigned a = static_cast<unsigned>(((color >> IM_COL32_A_SHIFT) & 255) * std::max(alpha, 0.0f) + 0.5f);
			return (color & ~IM_COL32_A_MASK) | (a << IM_COL32_A_SHIFT);
		}

		void Rect(float x, float y, float w, float h, ImU32 color, float r = 0.0f)
		{
			if (w > 0.0f && h > 0.0f)
				m_list->AddRectFilled(P(x, y), P(x + w, y + h), C(color), S(std::min(r, std::min(w, h) * 0.5f)));
		}
		void Frame(float x, float y, float w, float h, ImU32 color, float t = 3.0f, float r = 0.0f)
		{
			m_list->AddRect(P(x, y), P(x + w, y + h), C(color), S(r), S(t));
		}
		void GradV(float x, float y, float w, float h, ImU32 top, ImU32 bottom)
		{
			m_list->AddRectFilledMultiColor(P(x, y), P(x + w, y + h), C(top), C(top), C(bottom), C(bottom));
		}
		void GradH(float x, float y, float w, float h, ImU32 left, ImU32 right)
		{
			m_list->AddRectFilledMultiColor(P(x, y), P(x + w, y + h), C(left), C(right), C(right), C(left));
		}
		void Line(float x1, float y1, float x2, float y2, ImU32 color, float t = 2.0f)
		{
			m_list->AddLine(P(x1, y1), P(x2, y2), C(color), S(t));
		}
		void Circle(float x, float y, float r, ImU32 color) { m_list->AddCircleFilled(P(x, y), S(r), C(color)); }
		void Ring(float x, float y, float r, ImU32 color, float t = 3.0f) { m_list->AddCircle(P(x, y), S(r), C(color), 0, S(t)); }
		void Arc(float x, float y, float r, float from, float to, ImU32 color, float t)
		{
			if (to - from < 0.01f)
				return;
			m_list->PathArcTo(P(x, y), S(r), from, to);
			m_list->PathStroke(C(color), S(t));
		}
		// Convex shapes, in either direction (ImGui needs clockwise for its smooth edges).
		void Poly(const ImVec2* points, int count, ImU32 color)
		{
			std::vector<ImVec2> out(static_cast<size_t>(count));
			float area = 0.0f;
			for (int i = 0; i < count; i++)
			{
				const ImVec2 a = points[i], b = points[(i + 1) % count];
				area += a.x * b.y - b.x * a.y;
			}
			for (int i = 0; i < count; i++)
				out[static_cast<size_t>(area >= 0.0f ? i : count - 1 - i)] = P(points[i]);
			m_list->AddConvexPolyFilled(out.data(), count, C(color));
		}
		void Triangle(ImVec2 a, ImVec2 b, ImVec2 c, ImU32 color)
		{
			const ImVec2 points[] = {a, b, c};
			Poly(points, 3, color);
		}
		void Outline(const ImVec2* points, int count, ImU32 color, float t)
		{
			std::vector<ImVec2> out(static_cast<size_t>(count));
			for (int i = 0; i < count; i++)
				out[static_cast<size_t>(i)] = P(points[i]);
			m_list->AddPolyline(out.data(), count, C(color), S(t), ImDrawFlags_Closed);
		}

		// Fills the box and crops what does not fit, or (fill = false) fits the whole picture inside it.
		void Image(ImTextureData* texture, float x, float y, float w, float h, float a = 1.0f, float r = 0.0f, bool fill = true)
		{
			if (!texture || a <= 0.0f || texture->Width <= 0 || texture->Height <= 0)
				return;
			const float tw = static_cast<float>(texture->Width), th = static_cast<float>(texture->Height);
			ImVec2 uv0(0, 0), uv1(1, 1);
			if (fill)
			{
				const float k = std::max(w / tw, h / th);
				const float u = (1.0f - w / k / tw) * 0.5f, v = (1.0f - h / k / th) * 0.5f;
				uv0 = ImVec2(u, v);
				uv1 = ImVec2(1.0f - u, 1.0f - v);
			}
			else
			{
				const float k = std::min(w / tw, h / th);
				x += (w - tw * k) * 0.5f;
				y += (h - th * k) * 0.5f;
				w = tw * k;
				h = th * k;
			}
			const ImU32 tint = C(IM_COL32(255, 255, 255, static_cast<int>(std::min(a, 1.0f) * 255.0f + 0.5f)));
			if (r > 0.0f)
				m_list->AddImageRounded(texture->GetTexRef(), P(x, y), P(x + w, y + h), uv0, uv1, tint, S(r));
			else
				m_list->AddImage(texture->GetTexRef(), P(x, y), P(x + w, y + h), uv0, uv1, tint);
		}
		// Twelve strips, because one stretched quad would bend the picture.
		void Turned(ImTextureData* texture, const Turn& turn)
		{
			const int strips = std::fabs(turn.angle) < 0.01f ? 1 : 12;
			for (int i = 0; i < strips; i++)
			{
				const float u1 = static_cast<float>(i) / strips, u2 = static_cast<float>(i + 1) / strips;
				m_list->AddImageQuad(texture->GetTexRef(), P(turn.At(u1, 0)), P(turn.At(u2, 0)), P(turn.At(u2, 1)), P(turn.At(u1, 1)),
					ImVec2(u1, 0), ImVec2(u2, 0), ImVec2(u2, 1), ImVec2(u1, 1), C(IM_COL32_WHITE));
			}
		}
		void TurnedShade(const Turn& turn, ImU32 color)
		{
			const ImVec2 points[] = {turn.At(0, 0), turn.At(1, 0), turn.At(1, 1), turn.At(0, 1)};
			Poly(points, 4, color);
		}
		// Textured edges are not smoothed by ImGui; a thin line in the colour behind them hides the steps.
		void TurnedEdge(const Turn& turn, ImU32 color)
		{
			const ImVec2 points[] = {turn.At(0, 0), turn.At(1, 0), turn.At(1, 1), turn.At(0, 1)};
			Outline(points, 4, color, 2.0f);
		}
		// Moves everything drawn since `first` from the flat box to its turned position.
		int Mark() const { return m_list->VtxBuffer.Size; }
		void TurnSince(int first, float x, float y, float w, float h, const Turn& turn)
		{
			for (int i = first; i < m_list->VtxBuffer.Size; i++)
			{
				const ImVec2 p = ToCanvas(m_list->VtxBuffer[i].pos);
				m_list->VtxBuffer[i].pos = P(turn.At((p.x - x) / w, (p.y - y) / h));
			}
		}
		void ZoomSince(int first, float x, float y, float zoom)
		{
			const ImVec2 at = P(x, y);
			for (int i = first; i < m_list->VtxBuffer.Size; i++)
			{
				ImVec2& p = m_list->VtxBuffer[i].pos;
				p = ImVec2(at.x + (p.x - at.x) * zoom, at.y + (p.y - at.y) * zoom);
			}
		}
		void Shadow(float x, float y, float w, float h, float a = 0.4f, float s = 30.0f)
		{
			if (!m_shadow || a <= 0.0f)
				return;
			const float xs[] = {x - s, x + s, x + w - s, x + w + s}, ys[] = {y - s, y + s, y + h - s, y + h + s};
			constexpr float us[] = {0.0f, 47.0f / 96.0f, 49.0f / 96.0f, 1.0f};
			const ImU32 tint = C(IM_COL32(255, 255, 255, static_cast<int>(std::min(a, 1.0f) * 255.0f)));
			for (int i = 0; i < 3; i++)
			{
				for (int j = 0; j < 3; j++)
					m_list->AddImage(m_shadow->GetTexRef(), P(xs[i], ys[j]), P(xs[i + 1], ys[j + 1]), ImVec2(us[i], us[j]),
						ImVec2(us[i + 1], us[j + 1]), tint);
			}
		}

		float Width(const std::string& text, float size, bool bold = false) const
		{
			if (text.empty())
				return 0.0f;
			const float px = std::max(1.0f, S(size));
			const float width = Font(bold)->CalcTextSizeA(px, FLT_MAX, 0.0f, text.c_str(), text.c_str() + text.size()).x / m_scale;
			return width + (bold && !m_face.bold ? Heavier(size) : 0.0f);
		}
		std::string Fit(std::string text, float size, bool bold, float max) const
		{
			if (Width(text, size, bold) <= max)
				return text;
			while (text.size() > 1 && Width(text + "...", size, bold) > max)
			{
				do
					text.pop_back();
				while (text.size() > 1 && (static_cast<unsigned char>(text.back()) & 0xC0) == 0x80);
				if (static_cast<unsigned char>(text.back()) >= 0xC0)
					text.pop_back();
			}
			while (!text.empty() && text.back() == ' ')
				text.pop_back();
			return text + "...";
		}
		// Returns the width of what was drawn.
		float Text(std::string text, float x, float y, float size, ImU32 color, unsigned flags = Plain, float max = 0.0f)
		{
			if (text.empty())
				return 0.0f;
			const bool bold = (flags & Bold) != 0;
			if (max > 0.0f)
				text = Fit(std::move(text), size, bold, max);
			const float width = Width(text, size, bold);
			if (flags & Center)
				x -= width * 0.5f;
			else if (flags & Right)
				x -= width;
			ImFont* font = Font(bold);
			const float px = std::max(1.0f, S(size));
			ImFontBaked* baked = font->GetFontBaked(px);
			const ImVec2 top(P(x, y).x, P(x, y).y - baked->Ascent * (px / baked->Size));
			m_list->AddText(font, px, top, C(color), text.c_str(), text.c_str() + text.size());
			if (bold && !m_face.bold)
			{
				const int first = Mark();
				m_list->AddText(font, px, top, C(color), text.c_str(), text.c_str() + text.size());
				for (int i = first; i < m_list->VtxBuffer.Size; i++)
					m_list->VtxBuffer[i].pos.x += S(Heavier(size));
			}
			return width;
		}
		std::vector<std::string> Wrap(const std::string& text, float size, bool bold, float max) const
		{
			std::vector<std::string> rows;
			std::string row;
			size_t at = 0;
			while (at < text.size())
			{
				size_t end = text.find(' ', at);
				if (end == std::string::npos)
					end = text.size();
				const std::string word = text.substr(at, end - at);
				at = end + 1;
				if (word.empty())
					continue;
				const std::string next = row.empty() ? word : row + " " + word;
				if (!row.empty() && Width(next, size, bold) > max)
				{
					rows.push_back(row);
					row = word;
				}
				else
					row = next;
			}
			if (!row.empty())
				rows.push_back(row);
			return rows;
		}
		// Returns the height used.
		float Para(const std::string& text, float x, float y, float size, ImU32 color, float max, unsigned flags = Plain,
			float line_height = 1.4f, size_t lines = 9)
		{
			std::vector<std::string> rows = Wrap(text, size, (flags & Bold) != 0, max);
			if (rows.size() > lines)
			{
				rows.resize(lines);
				rows.back() += "...";
			}
			for (size_t i = 0; i < rows.size(); i++)
				Text(rows[i], x, y + static_cast<float>(i) * size * line_height, size, color, flags, max);
			return static_cast<float>(rows.size()) * size * line_height;
		}
		// A value between two arrows: what Left and Right change.
		void Value(const std::string& text, float x, float y, float size, ImU32 color, unsigned flags, float max)
		{
			const float arrow = size * 0.32f, gap = size * 0.55f;
			const std::string fitted = Fit(text, size, (flags & Bold) != 0, max - 2.0f * (arrow * 1.6f + gap));
			const float width = Width(fitted, size, (flags & Bold) != 0), total = width + 2.0f * (arrow * 1.6f + gap);
			if (flags & Right)
				x -= total;
			else if (flags & Center)
				x -= total * 0.5f;
			const float middle = y - size * 0.36f;
			Triangle(ImVec2(x, middle), ImVec2(x + arrow * 1.6f, middle - arrow), ImVec2(x + arrow * 1.6f, middle + arrow), color);
			Text(fitted, x + arrow * 1.6f + gap, y, size, color, flags & Bold);
			const float right = x + total;
			Triangle(ImVec2(right, middle), ImVec2(right - arrow * 1.6f, middle + arrow), ImVec2(right - arrow * 1.6f, middle - arrow), color);
		}

		void PushClip(float x, float y, float w, float h) { m_list->PushClipRect(P(x, y), P(x + w, y + h), true); }
		void PopClip() { m_list->PopClipRect(); }

		static const char* KeyLabel(Key key)
		{
			switch (key)
			{
				case Key::L1: return "L1";
				case Key::R1: return "R1";
				case Key::L2: return "L2";
				case Key::R2: return "R2";
				case Key::Options: return "OPTIONS";
				case Key::Touchpad: return "TOUCHPAD";
				default: return nullptr;
			}
		}
		// How far the button reaches to the right of x + 20.
		float KeyWidth(Key key) const
		{
			if (key == Key::LeftRight)
				return 64.0f;
			const char* label = KeyLabel(key);
			return label ? std::max(48.0f, Width(label, 24, true) + 24.0f) : 40.0f;
		}
		void Button(Key key, float x, float y, ImU32 ink, ImU32 ground)
		{
			const float r = 10.0f, t = 3.2f;
			if (key == Key::LeftRight)
			{
				Rect(x - 20, y - 20, 64, 40, ink, 10);
				Triangle(ImVec2(x - 8, y), ImVec2(x + 6, y - 9), ImVec2(x + 6, y + 9), ground);
				Triangle(ImVec2(x + 32, y), ImVec2(x + 18, y + 9), ImVec2(x + 18, y - 9), ground);
				return;
			}
			if (key == Key::Down)
			{
				Rect(x - 20, y - 20, 40, 40, ink, 10);
				Triangle(ImVec2(x - 9, y - 6), ImVec2(x + 9, y - 6), ImVec2(x, y + 8), ground);
				return;
			}
			if (const char* label = KeyLabel(key))
			{
				const float w = KeyWidth(key);
				Rect(x - 20, y - 20, w, 40, ink, 10);
				Text(label, x - 20 + w * 0.5f, y + 9, 24, ground, Bold | Center);
				return;
			}
			Circle(x, y, 20, ink);
			if (key == Key::Cross)
			{
				const float k = r * 0.72f;
				Line(x - k, y - k, x + k, y + k, ground, t);
				Line(x + k, y - k, x - k, y + k, ground, t);
			}
			else if (key == Key::Circle)
				Ring(x, y, r * 0.84f, ground, t);
			else if (key == Key::Square)
				Frame(x - r * 0.72f, y - r * 0.72f, r * 1.44f, r * 1.44f, ground, t, 1);
			else
			{
				const ImVec2 points[] = {{x, y - 1 - r * 0.92f}, {x + r * 0.95f, y - 1 + r * 0.68f}, {x - r * 0.95f, y - 1 + r * 0.68f}};
				Outline(points, 3, ground, t);
			}
		}
		// A row of buttons with what they do. Too wide for the TV: smaller gaps, then smaller text.
		void Hints(const std::vector<Hint>& hints, float x, float y, ImU32 ink, ImU32 ground, unsigned align = Plain)
		{
			float size = 26.0f, gap = 38.0f, total = 0.0f;
			std::vector<float> widths(hints.size());
			for (int attempt = 0; attempt < 4; attempt++)
			{
				total = -gap;
				for (size_t i = 0; i < hints.size(); i++)
				{
					widths[i] = KeyWidth(hints[i].key) + 12.0f + (*hints[i].text ? Width(hints[i].text, size) + gap : 0.0f);
					total += widths[i];
				}
				if (total <= W - 192.0f)
					break;
				if (gap > 24.0f)
					gap = 24.0f;
				else
					size = 24.0f;
			}
			if (align & Center)
				x -= total * 0.5f;
			for (size_t i = 0; i < hints.size(); i++)
			{
				Button(hints[i].key, x + 20, y, ink, ground);
				Text(hints[i].text, x + KeyWidth(hints[i].key) + 12.0f, y + 9, size, ink);
				x += widths[i];
			}
		}

	private:
		static float Heavier(float size) { return size * 0.034f; }
		ImFont* Font(bool bold) const
		{
			ImFont* font = bold && m_face.bold ? m_face.bold : m_face.regular;
			return font ? font : ImGui::GetFont();
		}

		ImDrawList* m_list;
		float m_scale;
		ImVec2 m_origin;
		Face m_face;
		ImTextureData* m_shadow;
	};

	struct FadeScope
	{
		FadeScope(Canvas& canvas, float alpha)
			: m_canvas(canvas)
			, m_previous(canvas.alpha)
		{
			canvas.alpha *= std::min(std::max(alpha, 0.0f), 1.0f);
		}
		~FadeScope() { m_canvas.alpha = m_previous; }
		FadeScope(const FadeScope&) = delete;
		FadeScope& operator=(const FadeScope&) = delete;

	private:
		Canvas& m_canvas;
		float m_previous;
	};
} // namespace PS4Theme
