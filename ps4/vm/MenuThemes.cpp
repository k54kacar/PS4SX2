// SPDX-License-Identifier: GPL-3.0+
// (AI-assisted) Menu themes, see MenuThemes.h. Needs proper testing on the console.
#include "MenuThemes.h"
#include "InGameMenuState.h"
#include "MenuCanvas.h"

#include "imgui_internal.h"

#include <cctype>
#include <cstdio>
#include <cstring>
#include <map>

namespace PS4Theme
{
	// --- Names and navigation -----------------------------------------------------------------------
	Id FromName(const std::string& name)
	{
		for (const Id id : {Id::Stage, Id::Index, Id::Crossbar})
		{
			if (name == Name(id))
				return id;
		}
		return Id::Classic;
	}
	const char* Name(Id id)
	{
		switch (id)
		{
			case Id::Stage: return "stage";
			case Id::Index: return "index";
			case Id::Crossbar: return "crossbar";
			default: return "classic";
		}
	}

	const std::vector<Page>& Pages(Id id)
	{
		static const std::vector<Page> stage = {Page::Recent, Page::Library, Page::Favorites, Page::Disc, Page::Settings};
		static const std::vector<Page> index = {Page::Recent, Page::Library, Page::Favorites, Page::Local, Page::Disc, Page::Settings};
		static const std::vector<Page> crossbar = {Page::Settings, Page::Disc, Page::Favorites, Page::Recent, Page::Library, Page::Network};
		static const std::vector<Page> classic = {Page::Library, Page::Disc, Page::Recent, Page::Favorites, Page::Settings};
		switch (id)
		{
			case Id::Stage: return stage;
			case Id::Index: return index;
			case Id::Crossbar: return crossbar;
			default: return classic;
		}
	}
	static size_t PageAt(Id id, Page page)
	{
		const std::vector<Page>& pages = Pages(id);
		return static_cast<size_t>(std::find(pages.begin(), pages.end(), page) - pages.begin());
	}
	bool HasPage(Id id, Page page) { return PageAt(id, page) < Pages(id).size(); }
	Page Home(Id) { return Page::Recent; }
	Page StepPage(Id id, Page page, int direction)
	{
		const std::vector<Page>& pages = Pages(id);
		const size_t at = PageAt(id, page), count = pages.size();
		if (at >= count)
			return Home(id);
		if (id == Id::Crossbar)
			return pages[direction > 0 ? std::min(at + 1, count - 1) : (at > 0 ? at - 1 : 0)];
		return pages[direction > 0 ? (at + 1) % count : (at + count - 1) % count];
	}
	bool MoveInList(Id id, Direction direction, size_t count, size_t& selected)
	{
		if (id == Id::Crossbar && (direction == Direction::Left || direction == Direction::Right))
			return false;
		int step = 0;
		if (id == Id::Stage)
			step = direction == Direction::Left ? -1 : direction == Direction::Right ? 1 : 0;
		else
			step = direction == Direction::Up ? -1 : direction == Direction::Down ? 1 : direction == Direction::Left ? -12 : 12;
		const long long last = static_cast<long long>(count) - 1;
		selected = static_cast<size_t>(std::max(0LL, std::min(last, static_cast<long long>(selected) + step)));
		return true;
	}
	char LetterOf(const std::string& title)
	{
		const unsigned char first = title.empty() ? 0 : static_cast<unsigned char>(title[0]);
		return first < 128 && std::isalpha(first) ? static_cast<char>(std::toupper(first)) : '#';
	}

	namespace
	{
		using namespace PS4GameMenu; // the rows of the pause menu
		static_assert(PauseRowCount == RowCount);
		constexpr unsigned PauseOrder[PauseRowCount] = {RowResume, RowSaveState, RowLoadState, RowResolution, RowAspect,
			RowOverlay, RowGameSettings, RowMainMenu, RowExit};
		constexpr const char* PauseNames[PauseRowCount] = {"Resume", "Resolution", "Aspect ratio", "Speed display", "Save state",
			"Load state", "Game settings", "Main menu", "Close PS4SX2"};

		unsigned PausePlace(unsigned row)
		{
			for (unsigned i = 0; i < PauseRowCount; i++)
			{
				if (PauseOrder[i] == row)
					return i;
			}
			return 0;
		}
	} // namespace

	unsigned StepPauseRow(Id id, unsigned row, int direction)
	{
		if (id == Id::Classic)
			return (row + PauseRowCount + static_cast<unsigned>(direction + static_cast<int>(PauseRowCount))) % PauseRowCount;
		const unsigned at = PausePlace(row);
		return PauseOrder[(at + PauseRowCount + static_cast<unsigned>(direction + static_cast<int>(PauseRowCount))) % PauseRowCount];
	}

	void ScaleDown(ArtResult& image, int height)
	{
		if (height <= 0 || image.height <= height || image.width <= 0)
			return;
		const int width = std::max(1, static_cast<int>(static_cast<long long>(image.width) * height / image.height));
		std::vector<unsigned char> out(static_cast<size_t>(width) * static_cast<size_t>(height) * 4);
		for (int y = 0; y < height; y++)
		{
			const int y0 = static_cast<int>(static_cast<long long>(y) * image.height / height);
			const int y1 = std::max(y0 + 1, static_cast<int>(static_cast<long long>(y + 1) * image.height / height));
			for (int x = 0; x < width; x++)
			{
				const int x0 = static_cast<int>(static_cast<long long>(x) * image.width / width);
				const int x1 = std::max(x0 + 1, static_cast<int>(static_cast<long long>(x + 1) * image.width / width));
				unsigned r = 0, g = 0, b = 0, a = 0;
				for (int sy = y0; sy < y1; sy++)
				{
					const unsigned char* p = &image.pixels[(static_cast<size_t>(sy) * static_cast<size_t>(image.width) + static_cast<size_t>(x0)) * 4];
					for (int sx = x0; sx < x1; sx++, p += 4)
					{
						r += p[0] * p[3];
						g += p[1] * p[3];
						b += p[2] * p[3];
						a += p[3];
					}
				}
				unsigned char* q = &out[(static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)) * 4];
				const unsigned count = static_cast<unsigned>((y1 - y0) * (x1 - x0));
				q[0] = static_cast<unsigned char>(a ? r / a : 0);
				q[1] = static_cast<unsigned char>(a ? g / a : 0);
				q[2] = static_cast<unsigned char>(a ? b / a : 0);
				q[3] = static_cast<unsigned char>(a / count);
			}
		}
		image.pixels = std::move(out);
		image.width = width;
		image.height = height;
	}

	namespace
	{
		// --- State of the GS thread -----------------------------------------------------------------
		enum Motion : unsigned
		{
			MoveList,     // Stage's covers, Index's first row, Crossbar's column
			MoveCategory, // Crossbar's row
			MoveSettings,
			MovePanel,
			MoveBackdrop,
			MoveBackdropArt,
			MovePause,
			MovePauseRow,
			MoveSlot, // the picture of another save state
			MotionCount,
		};

		struct Picture
		{
			ImTextureData* texture = nullptr;
			bool waiting = false;
			bool missing = false;
			double ask_again = 0.0; // missing now, but worth another look at this time
			double used = 0.0;
			size_t bytes = 0;
		};

		struct State
		{
			double time = 0.0;
			float dt = 0.016f;
			bool live = false;
			bool was_live = false;
			float motion[MotionCount] = {};
			bool moving[MotionCount] = {};

			ArtSource* source = nullptr;
			std::map<std::string, Picture> pictures;
			size_t bytes = 0;
			ImTextureData* shadow = nullptr;
			Face faces[3];

			Id theme = Id::Classic;
			Page page = Page::Recent;
			std::string toast;
			double toast_at = -10.0;
			unsigned letter_jumps = 0;
			double letter_at = -10.0;

			Game shown, previous; // Stage's backdrop
			std::string wanted;
			double wanted_at = 0.0;
			bool has_backdrop = false;

			bool card = false; // Stage: where the paused game picture is, in canvas units
			float card_x = 0, card_y = 0, card_w = 0, card_h = 0;
			std::string slot_shown; // save state slot whose picture is on screen
		};
		State s;

		// Values glide to their target; when all have arrived nothing needs to be drawn again.
		float Ease(Motion key, float to, float speed)
		{
			if (!s.moving[key])
			{
				s.moving[key] = true;
				return s.motion[key] = to;
			}
			float value = s.motion[key];
			value += (to - value) * (1.0f - std::exp(-speed * s.dt));
			if (std::fabs(to - value) < (std::fabs(to) > 20.0f ? 0.05f : 0.002f))
				value = to;
			else
				s.live = true;
			return s.motion[key] = value;
		}
		// A long way through a list: skip most of it instead of rushing past every game.
		float EaseList(Motion key, float to, float speed, float far, float near_by)
		{
			if (s.moving[key] && std::fabs(to - s.motion[key]) > far)
				s.motion[key] = to + (to > s.motion[key] ? -near_by : near_by);
			return Ease(key, to, speed);
		}
		void Restart(Motion key, float from)
		{
			s.motion[key] = from;
			s.moving[key] = true;
		}

		// --- Pictures ---------------------------------------------------------------------------------
		constexpr size_t PictureBudget = 72 * 1024 * 1024;

		void Drop(Picture& picture)
		{
			if (picture.texture)
			{
				s.bytes -= picture.bytes;
				if (s.source)
					s.source->Destroy(picture.texture);
			}
			picture = {};
		}

		void UpdatePictures()
		{
			if (!s.source)
				return;
			ArtResult result;
			for (int uploads = 0; uploads < 2 && s.source->Take(result);)
			{
				const auto found = s.pictures.find(result.key);
				if (found == s.pictures.end() || !found->second.waiting)
					continue; // no longer wanted, or asked for twice
				Picture& picture = found->second;
				picture.waiting = false;
				if (result.width <= 0 || result.height <= 0)
				{
					picture.missing = true;
					picture.ask_again = result.retry ? s.time + 20.0 : 1e30;
					continue;
				}
				auto* texture = new ImTextureData();
				texture->Create(ImTextureFormat_RGBA32, result.width, result.height);
				std::memcpy(texture->Pixels, result.pixels.data(), result.pixels.size());
				texture->UseColors = true;
				ImGui::RegisterUserTexture(texture);
				picture.texture = texture;
				picture.bytes = result.pixels.size();
				s.bytes += picture.bytes;
				uploads++;
				s.live = true;
			}
			// Scrolled past: ask only for what is on screen.
			size_t stale = 0;
			for (const auto& [key, picture] : s.pictures)
				stale += picture.waiting && picture.used < s.time - 0.25 ? 1 : 0;
			if (stale > 6)
			{
				s.source->Forget();
				for (auto it = s.pictures.begin(); it != s.pictures.end();)
					it = it->second.waiting ? s.pictures.erase(it) : std::next(it);
			}
			while (s.bytes > PictureBudget)
			{
				auto oldest = s.pictures.end();
				for (auto it = s.pictures.begin(); it != s.pictures.end(); ++it)
				{
					if (it->second.texture && it->second.used < s.time - 0.5 &&
						(oldest == s.pictures.end() || it->second.used < oldest->second.used))
						oldest = it;
				}
				if (oldest == s.pictures.end())
					break;
				Drop(oldest->second);
				s.pictures.erase(oldest);
			}
		}

		ImTextureData* GetPicture(Art kind, const std::string& name, int height)
		{
			if (name.empty() || !s.source)
				return nullptr;
			std::string key = std::to_string(static_cast<unsigned>(kind)) + ":" + std::to_string(height) + ":" + name;
			Picture& picture = s.pictures[key];
			picture.used = s.time;
			if (picture.texture)
				return picture.texture;
			if (picture.waiting || (picture.missing && s.time < picture.ask_again))
			{
				s.live = s.live || picture.waiting;
				return nullptr;
			}
			picture.waiting = true;
			picture.missing = false;
			ArtRequest request;
			request.kind = kind;
			(kind == Art::Cover || kind == Art::SaveState ? request.file : request.serial) = name;
			request.height = height;
			request.key = std::move(key);
			s.source->Request(std::move(request));
			s.live = true;
			return nullptr;
		}
		ImTextureData* Cover(const Game& game, int height) { return GetPicture(Art::Cover, game.cover, height); }

		// One soft shadow, stretched as nine slices.
		ImTextureData* ShadowTexture()
		{
			if (s.shadow)
				return s.shadow;
			constexpr int size = 96;
			s.shadow = new ImTextureData();
			s.shadow->Create(ImTextureFormat_RGBA32, size, size);
			for (int y = 0; y < size; y++)
			{
				for (int x = 0; x < size; x++)
				{
					// A 32 px square blurred by 13 px: the product of two error functions.
					const auto edge = [](float at) {
						const auto erf = [](float v) { return std::tanh(v * 1.2f); };
						return 0.5f * (erf((at - 31.5f) / 18.4f) - erf((at - 63.5f) / 18.4f));
					};
					const float peak = edge(47.5f);
					const float value = edge(static_cast<float>(x)) * edge(static_cast<float>(y)) / (peak * peak);
					const float border = std::min({x, y, size - 1 - x, size - 1 - y}) / 10.0f;
					unsigned char* p = static_cast<unsigned char*>(s.shadow->GetPixelsAt(x, y));
					p[0] = p[1] = p[2] = 0;
					p[3] = static_cast<unsigned char>(std::min(1.0f, value) * std::min(1.0f, border) * 255.0f);
				}
			}
			s.shadow->UseColors = true;
			ImGui::RegisterUserTexture(s.shadow);
			return s.shadow;
		}

		// --- Looks --------------------------------------------------------------------------------------
		struct Look
		{
			unsigned ground, panel, ink, mute, accent, on_accent, own;
			float r;
		};
		constexpr Look StageLook = {0x141821, 0x262c39, 0xffffff, 0xb4bdcb, 0xffffff, 0x141821, 0xffd166, 10};
		constexpr Look IndexLook = {0x0b45b5, 0x08358d, 0xffffff, 0xc3d5fb, 0xffffff, 0x0b3a9c, 0xffe08a, 4};

		struct Sky
		{
			float from; // hour
			unsigned top, low, far, near_by, sun;
		};
		constexpr Sky Skies[] = {{0, 0x0a1330, 0x28416e, 0x1a2c50, 0x0f1c38, 0xe8edf7}, {6, 0x38407c, 0xb0607a, 0x6d4568, 0x3c2d50, 0xffe0b8},
			{9, 0x1a5a9e, 0x3f86b8, 0x2c6a8c, 0x1c4a68, 0xfff3cf}, {18, 0x2a2c62, 0xb5523f, 0x6e3644, 0x3a2238, 0xffcf8f},
			{21, 0x0a1330, 0x28416e, 0x1a2c50, 0x0f1c38, 0xe8edf7}};
		float HourOf(int minutes) { return minutes >= 0 ? static_cast<float>(minutes % 1440) / 60.0f : 14.0f; }
		const Sky& SkyAt(float hour)
		{
			const Sky* sky = &Skies[0];
			for (const Sky& candidate : Skies)
			{
				if (candidate.from <= hour)
					sky = &candidate;
			}
			return *sky;
		}
		Look CrossbarLook(const Sky& sky) { return {sky.top, Mix(sky.top, 0xffffff, 0.14f), 0xffffff, 0xc9d5ea, 0xffffff, sky.near_by, 0xffd166, 12}; }
		Look LookOf(Id theme, int minutes)
		{
			return theme == Id::Stage ? StageLook : theme == Id::Index ? IndexLook : CrossbarLook(SkyAt(HourOf(minutes)));
		}

		Canvas MakeCanvas(Id theme)
		{
			const unsigned face = static_cast<unsigned>(theme);
			return Canvas(ImGui::GetBackgroundDrawList(), ImGui::GetIO().DisplaySize, face < 3 ? s.faces[face] : Face{}, ShadowTexture());
		}

		std::string Clock(int minutes)
		{
			if (minutes < 0)
				return {};
			char text[8];
			std::snprintf(text, sizeof(text), "%02d:%02d", (minutes / 60) % 24, minutes % 60);
			return text;
		}

		void BeginFrame(Id theme)
		{
			s.was_live = s.live;
			s.live = false;
			if (theme != s.theme)
			{
				std::fill(std::begin(s.moving), std::end(s.moving), false);
				s.theme = theme;
				s.has_backdrop = false;
			}
			UpdatePictures();
		}

		// --- Shared parts -------------------------------------------------------------------------------
		constexpr unsigned Inks[] = {0x7d2f3a, 0x28577e, 0x5a4a86, 0x8a5a24, 0x23675f, 0x8b3b62, 0x3d4f63, 0x6b6a2c, 0xa34a2b, 0x2f4aa0};
		unsigned HashOf(const std::string& text)
		{
			unsigned hash = 7;
			for (const char c : text)
				hash = hash * 31 + static_cast<unsigned char>(c);
			return hash;
		}
		unsigned InkOf(const std::string& title) { return Inks[HashOf(title) % (sizeof(Inks) / sizeof(Inks[0]))]; }

		enum class Icon
		{
			Gear,
			Disc,
			Heart,
			Clock,
			Grid,
			Network,
			Exit,
			Play,
			Save,
			Load,
			Screen,
			Speed,
		};
		void DrawIcon(Canvas& c, Icon icon, float x, float y, float r, ImU32 ink, ImU32 back)
		{
			switch (icon)
			{
				case Icon::Gear:
					for (int i = 0; i < 8; i++)
					{
						const float a = static_cast<float>(i) * Pi / 4.0f;
						c.Line(x + std::cos(a) * r * 0.6f, y + std::sin(a) * r * 0.6f, x + std::cos(a) * r, y + std::sin(a) * r, ink, r * 0.36f);
					}
					c.Circle(x, y, r * 0.72f, ink);
					c.Circle(x, y, r * 0.3f, back);
					break;
				case Icon::Disc:
					c.Circle(x, y, r, ink);
					c.Circle(x, y, r * 0.3f, back);
					c.Circle(x, y, r * 0.14f, ink);
					c.Arc(x, y, r * 0.66f, -1.3f, -0.3f, back, r * 0.12f);
					break;
				case Icon::Heart:
					c.Circle(x - r * 0.45f, y - r * 0.28f, r * 0.52f, ink);
					c.Circle(x + r * 0.45f, y - r * 0.28f, r * 0.52f, ink);
					c.Triangle(ImVec2(x - r * 0.93f, y - r * 0.06f), ImVec2(x + r * 0.93f, y - r * 0.06f), ImVec2(x, y + r * 0.95f), ink);
					break;
				case Icon::Clock:
					c.Circle(x, y, r, ink);
					c.Line(x, y, x, y - r * 0.6f, back, r * 0.17f);
					c.Line(x - r * 0.07f, y, x + r * 0.45f, y, back, r * 0.17f);
					break;
				case Icon::Grid:
					for (int i = 0; i < 4; i++)
						c.Rect(x - r * 0.9f + static_cast<float>(i % 2) * r, y - r * 0.9f + static_cast<float>(i / 2) * r, r * 0.8f, r * 0.8f, ink, r * 0.14f);
					break;
				case Icon::Network:
					c.Rect(x - r * 0.45f, y - r, r * 0.9f, r * 0.66f, ink, r * 0.12f);
					c.Rect(x - r, y + r * 0.34f, r * 0.9f, r * 0.66f, ink, r * 0.12f);
					c.Rect(x + r * 0.1f, y + r * 0.34f, r * 0.9f, r * 0.66f, ink, r * 0.12f);
					c.Line(x, y - r * 0.4f, x, y + r * 0.05f, ink, r * 0.14f);
					c.Line(x - r * 0.6f, y + r * 0.05f, x + r * 0.6f, y + r * 0.05f, ink, r * 0.14f);
					c.Line(x - r * 0.55f, y, x - r * 0.55f, y + r * 0.4f, ink, r * 0.14f);
					c.Line(x + r * 0.55f, y, x + r * 0.55f, y + r * 0.4f, ink, r * 0.14f);
					break;
				case Icon::Exit:
					c.Rect(x - r * 0.8f, y - r * 0.9f, r, r * 1.8f, ink, r * 0.12f);
					c.Line(x + r * 0.1f, y, x + r * 0.7f, y, ink, r * 0.2f);
					c.Triangle(ImVec2(x + r * 0.55f, y - r * 0.4f), ImVec2(x + r * 1.05f, y), ImVec2(x + r * 0.55f, y + r * 0.4f), ink);
					break;
				case Icon::Play:
					c.Triangle(ImVec2(x - r * 0.6f, y - r * 0.85f), ImVec2(x + r * 0.9f, y), ImVec2(x - r * 0.6f, y + r * 0.85f), ink);
					break;
				case Icon::Save:
				case Icon::Load:
				{
					const float d = icon == Icon::Save ? 1.0f : -1.0f;
					c.Rect(x - r * 0.85f, y - r * 0.85f, r * 1.7f, r * 1.7f, ink, r * 0.2f);
					c.Line(x, y - r * 0.45f * d, x, y + r * 0.2f * d, back, r * 0.2f);
					c.Triangle(ImVec2(x - r * 0.42f, y + r * 0.05f * d), ImVec2(x + r * 0.42f, y + r * 0.05f * d), ImVec2(x, y + r * 0.55f * d), back);
					break;
				}
				case Icon::Screen:
					c.Rect(x - r, y - r * 0.75f, r * 2, r * 1.3f, ink, r * 0.16f);
					c.Rect(x - r * 0.75f, y - r * 0.52f, r * 1.5f, r * 0.84f, back);
					c.Rect(x - r * 0.45f, y + r * 0.66f, r * 0.9f, r * 0.18f, ink);
					break;
				case Icon::Speed:
					c.Arc(x, y + r * 0.25f, r * 0.85f, Pi, 2.0f * Pi, ink, r * 0.24f);
					c.Line(x, y + r * 0.25f, x + r * 0.5f, y - r * 0.3f, ink, r * 0.18f);
					break;
			}
		}
		constexpr Icon PauseIcons[PauseRowCount] = {Icon::Play, Icon::Screen, Icon::Screen, Icon::Speed, Icon::Save, Icon::Load,
			Icon::Gear, Icon::Grid, Icon::Exit};

		// A game without a cover gets a designed one: its own colour, its title and a shape from its name.
		void StandIn(Canvas& c, const Game& game, float x, float y, float w, float h)
		{
			const float k = w / 280.0f, v = h / 400.0f;
			const unsigned hash = HashOf(game.title), ink = InkOf(game.title);
			const auto at = [&](float px, float py) { return ImVec2(x + px * k, y + py * v); };
			c.Rect(x, y, w, h, Rgb(ink));
			const ImU32 dark = Rgb(Mix(ink, 0x0c0f16, 0.55f));
			if (hash % 3 == 0)
			{
				const ImVec2 points[] = {at(0, 400), at(0, 250), at(280, 90.0f + static_cast<float>(hash % 90)), at(280, 400)};
				c.Poly(points, 4, dark);
			}
			else if (hash % 3 == 1)
				c.Circle(x + w * 0.5f, y + 285 * v, 105 * std::min(k, v), dark);
			else
			{
				c.Triangle(at(0, 400), at(80, 200), at(180, 400), dark);
				c.Triangle(at(100, 400), at(200, 150), at(280, 400), dark);
			}
			c.Circle(x + (60.0f + static_cast<float>(hash % 160)) * k, y + (205.0f + static_cast<float>(hash % 50)) * v,
				(26.0f + static_cast<float>(hash % 20)) * k, Rgb(Mix(ink, 0xffffff, 0.35f)));
			if (w >= 140.0f)
				c.Para(game.title, x + 20 * k, y + 52 * v, 33 * k, Rgb(0xffffff), w - 40 * k, Bold, 1.14f, 4);
		}
		void DrawCover(Canvas& c, const Game& game, float x, float y, float w, float h, int height, float r)
		{
			if (ImTextureData* cover = Cover(game, height))
				c.Image(cover, x, y, w, h, 1.0f, game.cover_3d ? 0.0f : r, !game.cover_3d);
			else
				StandIn(c, game, x, y, w, h);
		}

		// Stands in for a background or a screenshot that is not there.
		void Backdrop(Canvas& c, const std::string& title, float x, float y, float w, float h)
		{
			const unsigned ink = InkOf(title);
			c.GradV(x, y, w, h, Rgb(Mix(ink, 0xffffff, 0.18f)), Rgb(Mix(ink, 0x0a0d14, 0.7f)));
			c.Circle(x + w * 0.74f, y + h * 0.33f, h * 0.22f, Rgb(Mix(ink, 0xffffff, 0.4f), 0.35f));
			const ImU32 hill = Rgb(Mix(ink, 0x05070c, 0.72f));
			constexpr float ridge[] = {0.69f, 0.49f, 0.73f, 0.56f, 0.78f};
			const ImDrawListFlags flags = c.List()->Flags;
			c.List()->Flags &= ~ImDrawListFlags_AntiAliasedFill; // neighbours share their edges
			for (int i = 0; i < 4; i++)
			{
				const float x1 = x + w * static_cast<float>(i) / 4.0f, x2 = x + w * static_cast<float>(i + 1) / 4.0f;
				const ImVec2 points[] = {ImVec2(x1, y + h * ridge[i]), ImVec2(x2, y + h * ridge[i + 1]), ImVec2(x2, y + h), ImVec2(x1, y + h)};
				c.Poly(points, 4, hill);
			}
			c.List()->Flags = flags;
		}
		void Screenshot(Canvas& c, const Game& game, Art kind, float x, float y, float w, float h, float r)
		{
			if (ImTextureData* picture = GetPicture(kind, game.serial, 0))
				c.Image(picture, x, y, w, h, 1.0f, r);
			else
				Backdrop(c, game.title, x, y, w, h);
		}

		// Rings with a colour for every corner; imgui blends in between. radii goes from the middle to the edge.
		template <typename F>
		void Rings(Canvas& c, float x, float y, float r, const float* radii, int count, F&& color)
		{
			constexpr int Steps = 144;
			ImDrawList* list = c.List();
			const ImVec2 uv = ImGui::GetFontTexUvWhitePixel();
			list->PrimReserve((count - 1) * Steps * 6, count * (Steps + 1));
			const unsigned first = list->_VtxCurrentIdx;
			for (int i = 0; i < count - 1; i++)
			{
				for (int j = 0; j < Steps; j++)
				{
					const unsigned a = first + static_cast<unsigned>(i * (Steps + 1) + j), b = a + Steps + 1;
					for (const unsigned v : {a, b, b + 1, a, b + 1, a + 1})
						list->PrimWriteIdx(static_cast<ImDrawIdx>(v));
				}
			}
			for (int i = 0; i < count; i++)
			{
				for (int j = 0; j <= Steps; j++)
				{
					const float a = 2.0f * Pi * static_cast<float>(j) / Steps;
					list->PrimWriteVtx(c.P(x + std::cos(a) * radii[i] * r, y + std::sin(a) * radii[i] * r), uv, c.C(color(a, radii[i])));
				}
			}
		}

		// The angle between two directions, 0 to pi.
		float Apart(float a, float b)
		{
			const float d = std::fabs(std::fmod(a - b, 2.0f * Pi));
			return d > Pi ? 2.0f * Pi - d : d;
		}

		constexpr float LightAngle = -0.95f; // the lamp above the disc, up and to the right
		void DiscShadow(Canvas& c, float x, float y, float r)
		{
			constexpr float radii[] = {0.86f, 1.0f, 1.09f, 1.2f};
			Rings(c, x, y + r * 0.055f, r, radii, 4, [](float, float q) {
				return IM_COL32(0, 0, 0, q < 0.9f ? 150 : q < 1.05f ? 118 : q < 1.15f ? 38 : 0);
			});
		}

		// The shiny side: brushed metal, and the light of the lamp broken into colours.
		ImU32 DiscMetal(float a, float q, float turn, float colors)
		{
			const float metal = 0.71f + 0.13f * std::cos(2.0f * (a - LightAngle)) + 0.045f * std::cos(5.0f * a + 1.3f) + 0.03f * std::cos(9.0f * a - 0.4f);
			float rgb[3] = {metal * 0.97f, metal * 1.0f, metal * 1.05f};
			for (const float lamp : {LightAngle, LightAngle + Pi, LightAngle + 1.9f})
			{
				const float width = lamp == LightAngle ? 0.5f : 0.34f, d = Apart(a, lamp);
				const float light = std::exp(-(d * d) / (width * width)) * (lamp == LightAngle ? 1.0f : 0.72f) * colors;
				const float side = std::sin(a - lamp);
				const float phase = q * 5.6f + side * 4.4f + std::sin(turn) * 0.9f;
				for (int k = 0; k < 3; k++)
					rgb[k] += light * (0.11f + 0.26f * std::cos(phase - static_cast<float>(k) * 2.09f));
			}
			const auto byte = [](float v) { return static_cast<int>(std::min(std::max(v, 0.0f), 1.0f) * 255.0f + 0.5f); };
			return IM_COL32(byte(rgb[0]), byte(rgb[1]), byte(rgb[2]), 255);
		}

		void DiscHub(Canvas& c, float x, float y, float r)
		{
			constexpr float radii[] = {0.125f, 0.2f, 0.29f};
			Rings(c, x, y, r, radii, 3, [](float a, float q) {
				const int v = static_cast<int>(196.0f + 34.0f * std::cos(2.0f * (a - LightAngle)) - (q > 0.25f ? 26.0f : 0.0f));
				return IM_COL32(v - 6, v, v + 8, 255);
			});
			c.Ring(x, y, r * 0.29f, IM_COL32(40, 48, 60, 120), 2);
			c.Ring(x, y, r * 0.235f, IM_COL32(255, 255, 255, 120), 2);
			c.Ring(x, y, r * 0.225f, IM_COL32(40, 48, 60, 70), 2);
			c.Ring(x, y, r * 0.127f, IM_COL32(30, 36, 46, 170), 2.5f);
		}

		// The shiny side of a PS2 DVD.
		void DrawSilverDisc(Canvas& c, float x, float y, float r, float turn)
		{
			DiscShadow(c, x, y, r);
			float radii[15];
			for (int i = 0; i < 15; i++)
				radii[i] = 0.36f + 0.61f * static_cast<float>(i) / 14.0f;
			Rings(c, x, y, r, radii, 15, [turn](float a, float q) { return DiscMetal(a, q, turn, 1.0f); });
			constexpr float inner[] = {0.29f, 0.36f}, edge[] = {0.97f, 1.0f};
			Rings(c, x, y, r, inner, 2, [turn](float a, float q) { return DiscMetal(a, q, turn, 0.15f); });
			Rings(c, x, y, r, edge, 2, [turn](float a, float q) { return DiscMetal(a + 0.6f, q, turn, 0.1f); });
			for (const float q : {0.36f, 0.52f, 0.71f, 0.86f, 0.965f})
				c.Ring(x, y, r * q, IM_COL32(20, 28, 42, q > 0.9f || q < 0.4f ? 80 : 20), 1.6f);
			DiscHub(c, x, y, r);
			c.Ring(x, y, r - 1, IM_COL32(255, 255, 255, 190), 2.5f);
		}

		// (AI-assisted) The Disc page: a disc half out of its case. The group keeps the middle and the height of a disc with radius r.
		void DrawDisc(Canvas& c, const Game& game, float x, float y, float r, float turn, bool out)
		{
			const float h = r * 2.0f, w = h * 0.705f, d = r * 0.94f, slide = out ? 1.36f : 1.2f;
			const float left = x - (w + d * slide) * 0.5f;
			DrawSilverDisc(c, left + w + d * (slide - 1.0f), y, d, turn);
			// A 3D cover is a picture of a box with nothing around it: no shine or edge on that nothing.
			if (game.cover_3d && Cover(game, 640))
			{
				c.Shadow(left + w * 0.08f, y - r + 20, w * 0.84f, h - 16, 0.75f, 34);
				DrawCover(c, game, left, y - r, w, h, 640, 0);
				return;
			}
			c.Shadow(left, y - r + 12, w, h, 0.75f, 34);
			DrawCover(c, game, left, y - r, w, h, 640, 8);
			c.GradH(left, y - r, 16, h, IM_COL32(255, 255, 255, 70), IM_COL32(255, 255, 255, 0));
			c.Frame(left, y - r, w, h, IM_COL32(255, 255, 255, 60), 2, 8);
		}

		const Game* Selected(const Launcher& l)
		{
			if (!l.games || l.games->empty())
				return nullptr;
			return &(*l.games)[std::min(l.selected, l.games->size() - 1)];
		}
		bool IsGame(const Game* game) { return game && !game->path.empty(); }

		const char* PlayHint(const Game& game) { return game.saves.empty() ? "Start" : "Continue"; }
		std::string PlayLine(const Game& game)
		{
			if (!game.saves.empty())
				return "Continues from slot " + std::to_string(game.saves[0].number) + ", saved " + game.saves[0].when;
			return game.last.empty() ? "Not played yet" : "Last played " + game.last;
		}
		std::vector<Hint> GameHints(const Game& game)
		{
			std::vector<Hint> hints = {{Key::Cross, PlayHint(game)}};
			if (!game.saves.empty())
				hints.push_back({Key::Triangle, "Save states"});
			hints.push_back({Key::Square, game.favorite ? "Remove favorite" : "Favorite"});
			hints.push_back({Key::Options, "Game settings"});
			return hints;
		}
		std::vector<Hint> DiscHints(const Launcher& l, const Game* disc)
		{
			if (l.copying)
				return {{Key::Square, "Cancel copy"}};
			if (!IsGame(disc))
				return {{Key::Triangle, "Look again"}, {Key::Touchpad, "Eject"}};
			std::vector<Hint> hints = {{Key::Cross, "Start"}};
			if (!disc->saves.empty())
				hints.push_back({Key::Down, "Save states"});
			hints.insert(hints.end(), {{Key::Square, "Copy to this PS4"}, {Key::Options, "Game settings"},
				{Key::Triangle, "Look again"}, {Key::Touchpad, "Eject"}});
			return hints;
		}
		std::string DiscLine(const Launcher& l, const Game* disc)
		{
			if (!l.status.empty())
				return l.status;
			return IsGame(disc) ? "Ready to play from the disc" : "Insert a PS2 disc, then press Triangle";
		}

		// Nothing in this list: what to do about it.
		std::string EmptyLine(const Launcher& l)
		{
			switch (l.page)
			{
				case Page::Favorites: return "Press Square on a game to keep it here.";
				case Page::Recent: return "Games you play show up here. Pick one from All games.";
				case Page::Network: return "Set up your share in /data/PS4SX2/smb.ini, then press the touchpad to look again.";
				default: return "Put .iso, .bin or .chd files in /data/PS4SX2/games, then press the touchpad to look again.";
			}
		}
		const char* EmptyTitle(Page page)
		{
			switch (page)
			{
				case Page::Favorites: return "No favorites yet";
				case Page::Recent: return "Nothing played yet";
				case Page::Network: return "No games on the network";
				case Page::Local: return "No games on this PS4";
				default: return "No games found";
			}
		}

		// The settings with the choices and their explanation beside the list.
		void DrawSettingsList(Canvas& c, const Look& t, const Settings& settings, float x, float y, float w, float h)
		{
			constexpr float row_h = 62.0f;
			const size_t count = settings.rows.size();
			if (count == 0)
				return;
			const size_t selected = std::min(settings.selected, count - 1);
			const float lw = w * 0.6f;
			const int seen = static_cast<int>(h / row_h);
			const float last = std::max(0.0f, static_cast<float>(count) - static_cast<float>(seen));
			const float first = Ease(MoveSettings, std::min(last, std::max(0.0f, static_cast<float>(selected) - std::floor(static_cast<float>(seen) * 0.5f))), 15.0f);
			c.PushClip(x - 8, y, lw + 16, static_cast<float>(seen) * row_h);
			for (size_t i = 0; i < count; i++)
			{
				const SettingRow& row = settings.rows[i];
				const float ry = y + (static_cast<float>(i) - first) * row_h;
				if (ry < y - row_h || ry > y + static_cast<float>(seen) * row_h)
					continue;
				if (row.kind == SettingRow::Kind::Header)
				{
					c.Text(row.label, x, ry + 44, 28, Rgb(t.accent), Bold, lw);
					continue;
				}
				const bool on = i == selected;
				if (on)
					c.Rect(x - 8, ry + 2, lw + 16, row_h - 4, Rgb(t.accent), t.r);
				const ImU32 ink = Rgb(on ? t.on_accent : t.ink);
				c.Text(row.label, x + 16, ry + 41, 28, ink, Plain, row.value.empty() ? lw - 32 : lw * 0.55f);
				const ImU32 value = Rgb(on ? t.on_accent : row.changed ? t.own : t.mute);
				const bool steps = row.kind == SettingRow::Kind::Option || row.kind == SettingRow::Kind::Patch;
				if (on && steps)
					c.Value(row.value, x + lw - 16, ry + 41, 27, value, Right | (row.changed ? Bold : Plain), lw * 0.44f);
				else
					c.Text(row.value, x + lw - 16, ry + 41, 27, value, Right | (row.changed ? Bold : Plain), lw * 0.40f);
			}
			c.PopClip();

			const SettingRow& row = settings.rows[selected];
			const float px = x + lw + 72, pw = w - lw - 72;
			const float title = c.Para(row.label, px, y + 44, 38, Rgb(t.ink), pw, Bold, 1.15f, 3);
			const float used = c.Para(row.description, px, y + 58 + title, 26, Rgb(t.mute), pw, Plain, 1.4f, 7);
			float vy = y + 58 + title + used + 22;
			const size_t choices = row.choices.size();
			// Long lists show the part around the choice.
			const size_t room = static_cast<size_t>(std::max(3.0f, std::min(9.0f, (y + h - vy - 50.0f) / 44.0f)));
			const size_t at = row.choice < 0 ? 0 : static_cast<size_t>(row.choice);
			const size_t from = choices > room ? std::min(choices - room, at > room / 2 ? at - room / 2 : 0) : 0;
			for (size_t i = from; i < choices && i < from + room; i++)
			{
				const bool on = static_cast<int>(i) == row.choice;
				if (on)
					c.Circle(px + 12, vy - 9, 12, Rgb(t.accent));
				else
					c.Ring(px + 12, vy - 9, 11, Rgb(t.mute), 2.5f);
				c.Text(row.choices[i] + (static_cast<int>(i) == row.default_choice ? "  (default)" : ""), px + 40, vy, 26,
					Rgb(on ? t.ink : t.mute), on ? Bold : Plain, pw - 40);
				vy += 44;
			}
			if (settings.game && (row.kind == SettingRow::Kind::Option || row.kind == SettingRow::Kind::Patch))
				c.Para(row.changed ? "Set for this game only." : "Follows the setting for all games.", px, vy + 12, 25,
					Rgb(row.changed ? t.own : t.mute), pw);
		}
		std::vector<Hint> SettingsHints(const Settings& settings)
		{
			const SettingRow::Kind kind = settings.rows.empty() ? SettingRow::Kind::Option :
			                                                      settings.rows[std::min(settings.selected, settings.rows.size() - 1)].kind;
			std::vector<Hint> hints;
			if (kind == SettingRow::Kind::SaveState && !settings.running)
				hints = {{Key::Cross, "Start here"}, {Key::Square, "Delete"}};
			else if (kind == SettingRow::Kind::SaveState)
				hints = {{Key::Square, "Delete"}};
			else if (kind == SettingRow::Kind::Action)
				hints = {{Key::Cross, "Choose"}};
			else
				hints = {{Key::LeftRight, "Change"}, {Key::Square, settings.game ? "Follow all games" : "Default"}};
			hints.push_back({Key::L2, ""});
			hints.push_back({Key::R2, "Next group"});
			return hints;
		}

		// Settings of one game: a sheet from the right, the page stays visible beside it.
		void DrawPanel(Canvas& c, const Look& t, const Settings& settings, const Game& game)
		{
			if (!s.moving[MovePanel])
				Restart(MovePanel, 0.0f);
			const float x = 500 + (1.0f - Ease(MovePanel, 1.0f, 15.0f)) * 300;
			c.Rect(0, 0, W, H, IM_COL32(6, 9, 16, 140));
			c.Rect(x, 0, W - x, H, Rgb(t.ground));
			DrawCover(c, game, x + 72, 56, 84, 120, 300, 4);
			c.Text(settings.game_title, x + 184, 108, 44, Rgb(t.ink), Bold, W - x - 280);
			c.Text(settings.running ? "Settings for this game only" : "Settings for this game only, used the next time it starts",
				x + 184, 152, 26, Rgb(t.mute), Plain, W - x - 280);
			DrawSettingsList(c, t, settings, x + 72, 216, W - x - 144, 744);
			std::vector<Hint> hints = SettingsHints(settings);
			hints.push_back({Key::Circle, "Back"});
			c.Hints(hints, x + 72, 1020, Rgb(t.ink), Rgb(t.ground));
		}

		void DrawExit(Canvas& c, const Look& t, bool confirm)
		{
			c.Rect(0, 0, W, H, IM_COL32(6, 9, 16, 158));
			c.Shadow(560, 350, 800, 380, 0.6f, 40);
			c.Rect(560, 350, 800, 380, Rgb(t.ground), t.r * 2);
			c.Text("Close PS4SX2?", W / 2, 446, 52, Rgb(t.ink), Bold | Center);
			c.Text("You go back to the PS4 home screen.", W / 2, 500, 28, Rgb(t.mute), Center, 720);
			for (int i = 0; i < 2; i++)
			{
				const bool on = (i == 0) == confirm;
				const float x = 640.0f + static_cast<float>(i) * 330.0f;
				c.Rect(x, 560, 310, 88, Rgb(on ? t.accent : t.panel), t.r);
				c.Text(i == 0 ? "Close" : "Stay", x + 155, 615, 32, Rgb(on ? t.on_accent : t.ink), Bold | Center);
			}
		}

		void DrawPill(Canvas& c, const Look& t, const std::string& text, float alpha, float y)
		{
			FadeScope fade(c, alpha);
			const std::string fitted = c.Fit(text, 30, true, W - 260);
			const float w = c.Width(fitted, 30, true) + 72;
			c.Shadow(W / 2 - w / 2, y, w, 76, 0.5f, 24);
			c.Rect(W / 2 - w / 2, y, w, 76, Rgb(t.accent), t.r * 1.5f);
			c.Text(fitted, W / 2, y + 49, 30, Rgb(t.on_accent), Bold | Center);
		}
		// `keep`: stays until the text changes.
		void DrawToast(Canvas& c, const Look& t, const std::string& text, bool keep, float y = 884.0f)
		{
			if (text != s.toast)
			{
				s.toast = text;
				s.toast_at = s.time;
			}
			if (text.empty())
				return;
			const float age = static_cast<float>(s.time - s.toast_at);
			// Long messages stay longer.
			const float stay = 1.6f + static_cast<float>(text.size()) * 0.035f;
			if (!keep && age > stay)
				return;
			const float out = keep ? 1.0f : (stay - age) / 0.26f;
			s.live = true;
			DrawPill(c, t, text, std::min(1.0f, std::min(age / 0.14f, out)), y);
		}
		void DrawLetter(Canvas& c, const Look& t, const Launcher& l)
		{
			if (l.letter_jumps != s.letter_jumps)
			{
				s.letter_jumps = l.letter_jumps;
				s.letter_at = s.time;
			}
			const float age = static_cast<float>(s.time - s.letter_at);
			const Game* game = Selected(l);
			if (age > 0.75f || !IsGame(game))
				return;
			s.live = true;
			FadeScope fade(c, (0.75f - age) / 0.2f);
			c.Rect(W / 2 - 110, 400, 220, 220, Rgb(t.accent), t.r * 2);
			c.Text(std::string(1, LetterOf(game->title)), W / 2, 562, 150, Rgb(t.on_accent), Bold | Center);
		}

		// --- Stage: one game at a time, on its own artwork ----------------------------------------------
		void StageBackdrop(Canvas& c, const Game* game, float dim)
		{
			// Wait until the selection rests a moment, so scrolling does not load every background.
			const std::string wanted = game ? game->serial + game->title : std::string();
			if (wanted != s.wanted)
			{
				s.wanted = wanted;
				s.wanted_at = s.time;
			}
			const std::string current = s.shown.serial + s.shown.title;
			if (wanted != current && (!s.has_backdrop || s.time - s.wanted_at > 0.12))
			{
				s.previous = s.shown;
				s.shown = game ? *game : Game{};
				Restart(MoveBackdrop, s.has_backdrop ? 0.0f : 1.0f);
				Restart(MoveBackdropArt, 0.0f);
				s.has_backdrop = true;
			}
			else if (wanted != current)
				s.live = true;
			const float fade = Ease(MoveBackdrop, 1.0f, 7.0f);
			c.Rect(0, 0, W, H, Rgb(0x141821));
			if (fade < 1.0f && !s.previous.title.empty())
			{
				ImTextureData* old = GetPicture(Art::Background, s.previous.serial, 0);
				if (old)
					c.Image(old, 0, 0, W, H);
				else
					Backdrop(c, s.previous.title, 0, 0, W, H);
			}
			if (!s.shown.title.empty())
			{
				FadeScope scope(c, fade);
				ImTextureData* art = GetPicture(Art::Background, s.shown.serial, 0);
				const float arrived = art ? Ease(MoveBackdropArt, 1.0f, 9.0f) : 0.0f;
				if (arrived < 1.0f)
					Backdrop(c, s.shown.title, 0, 0, W, H);
				c.Image(art, 0, 0, W, H, arrived);
			}
			c.Rect(0, 0, W, H, Rgb(0x0c0f18, dim));
			c.GradV(0, 0, W, 220, Rgb(0x0c0f18, 0.8f), Rgb(0x0c0f18, 0.0f));
			c.GradV(0, 540, W, 300, Rgb(0x0c0f18, 0.0f), Rgb(0x0c0f18, 0.93f));
			c.Rect(0, 840, W, 240, Rgb(0x0c0f18, 0.93f));
		}

		void StageCover(Canvas& c, const Game& game, const Turn& turn, float shade)
		{
			const ImU32 tint = IM_COL32(static_cast<int>(255 - 249 * shade), static_cast<int>(255 - 247 * shade), static_cast<int>(255 - 241 * shade), 255);
			const int first = c.Mark();
			if (ImTextureData* cover = Cover(game, 540))
			{
				Turn fitted = turn;
				if (game.cover_3d)
					fitted.w = std::min(turn.w * 1.12f, turn.h * static_cast<float>(cover->Width) / static_cast<float>(cover->Height));
				c.Turned(cover, fitted);
			}
			else
			{
				StandIn(c, game, 0, 0, turn.w, turn.h);
				c.TurnSince(first, 0, 0, turn.w, turn.h, turn);
			}
			ImDrawList* list = c.List();
			for (int i = first; i < list->VtxBuffer.Size; i++)
			{
				ImU32& color = list->VtxBuffer[i].col;
				const auto part = [&](int shift) { return (((color >> shift) & 255) * ((tint >> shift) & 255) / 255) << shift; };
				color = part(IM_COL32_R_SHIFT) | part(IM_COL32_G_SHIFT) | part(IM_COL32_B_SHIFT) | (color & IM_COL32_A_MASK);
			}
			if (!game.cover_3d && std::fabs(turn.angle) > 0.01f)
				c.TurnedEdge(turn, IM_COL32(14, 17, 26, 120));
		}

		const char* PageName(Page page)
		{
			switch (page)
			{
				case Page::Library: return "All games";
				case Page::Disc: return "Disc";
				case Page::Recent: return "Recent";
				case Page::Favorites: return "Favorites";
				case Page::Local: return "On this PS4";
				case Page::Network: return "On the network";
				default: return "Settings";
			}
		}

		void DrawStage(Canvas& c, const Launcher& l)
		{
			const Look& t = StageLook;
			const Game* game = Selected(l);
			if (l.page == Page::Settings)
				c.Rect(0, 0, W, H, Rgb(t.ground));
			else
				StageBackdrop(c, IsGame(game) ? game : nullptr, 0.3f);
			const ImU32 white = Rgb(0xffffff), dark = Rgb(t.on_accent), soft = Rgb(0xdbe2ec);
			float x = 96;
			c.Button(Key::L1, x + 20, 82, white, dark);
			x += 76;
			for (const Page page : Pages(Id::Stage))
			{
				const bool on = page == l.page;
				const float w = c.Width(PageName(page), 32, true);
				c.Text(PageName(page), x, 93, 32, Rgb(on ? 0xffffff : 0xc6cedb), on ? Bold : Plain);
				if (on)
					c.Rect(x, 110, w, 5, white, 2);
				x += w + 44;
			}
			c.Button(Key::R1, x + 8, 82, white, dark);
			c.Text(Clock(l.minutes), W - 96, 93, 32, white, Right);

			if (l.page == Page::Settings)
			{
				if (l.settings && !l.settings->game)
				{
					DrawSettingsList(c, t, *l.settings, 96, 190, W - 192, 744);
					std::vector<Hint> hints = SettingsHints(*l.settings);
					hints.push_back({Key::Circle, "Back"});
					c.Hints(hints, 96, 1012, white, Rgb(t.ground));
				}
				return;
			}
			if (l.page == Page::Disc)
			{
				if (IsGame(game))
					DrawDisc(c, *game, W / 2, 470, 260, l.copying ? static_cast<float>(std::fmod(s.time * 2.0, 2.0 * Pi)) : 0.5f, l.copying);
				else
					c.Ring(W / 2, 470, 258, IM_COL32(255, 255, 255, 115), 4);
				c.Text(game ? game->title : "No disc in the drive", W / 2, 838, 58, white, Bold | Center, 1600);
				c.Text(DiscLine(l, game), W / 2, 890, 30, soft, Center, 1700);
				if (l.copying)
				{
					s.live = true;
					c.Rect(W / 2 - 300, 916, 600, 10, IM_COL32(255, 255, 255, 64), 5);
					c.Rect(W / 2 - 300, 916, 600 * l.copy_progress, 10, white, 5);
				}
				std::vector<Hint> hints = DiscHints(l, game);
				hints.push_back({Key::Circle, "Back"});
				c.Hints(hints, W / 2, 1000, white, dark, Center);
				return;
			}
			if (!IsGame(game))
			{
				c.Text(EmptyTitle(l.page), W / 2, 500, 58, white, Bold | Center);
				c.Text(EmptyLine(l), W / 2, 560, 30, soft, Center, 1700);
				c.Hints({{Key::Touchpad, "Look for new games"}}, W / 2, 1000, white, dark, Center);
				return;
			}
			const Games& games = *l.games;
			const int count = static_cast<int>(games.size()), selected = static_cast<int>(std::min(l.selected, games.size() - 1));
			const float at = EaseList(MoveList, static_cast<float>(selected), 13.0f, 12.0f, 4.0f);
			const int middle = static_cast<int>(std::lround(at));
			const auto draw = [&](int i) {
				if (i < 0 || i >= count)
					return;
				const float p = static_cast<float>(i) - at, near_by = std::min(1.0f, std::fabs(p));
				const float side = p < 0 ? -1.0f : p > 0 ? 1.0f : 0.0f, far = std::max(0.0f, std::fabs(p) - 1.0f);
				const Turn turn = {W / 2 + side * (near_by * 380 + far * 158), 470, 378, 540, side * near_by * 1.02f, near_by * 420 + far * 90};
				if (near_by < 0.5f)
					c.Shadow(turn.cx - 189, 200, 378, 540, 0.75f * (1.0f - near_by), 46);
				StageCover(c, games[static_cast<size_t>(i)], turn, std::min(0.85f, near_by * 0.26f + far * 0.11f));
			};
			for (int d = 4; d > 0; d--)
			{
				draw(middle - d);
				draw(middle + d);
			}
			draw(middle);
			c.Text(game->title, W / 2, 838, 58, white, Bold | Center, 1600);
			c.Text(PlayLine(*game), W / 2, 890, 30, soft, Center);
			if (game->favorite && std::fabs(static_cast<float>(selected) - at) < 0.2f)
			{
				c.Circle(W / 2 + 152, 240, 24, white);
				DrawIcon(c, Icon::Heart, W / 2 + 152, 241, 14, Rgb(0xe0344e), white);
			}
			std::vector<Hint> hints = GameHints(*game);
			hints.push_back({Key::L2, ""});
			hints.push_back({Key::R2, "Next letter"});
			c.Hints(hints, W / 2, 1000, white, dark, Center);
		}

		// --- Index: a fast list with everything about the game beside it ---------------------------------
		void DrawIndex(Canvas& c, const Launcher& l)
		{
			const Look& t = IndexLook;
			const ImU32 white = Rgb(0xffffff), ground = Rgb(t.ground), mute = Rgb(t.mute);
			c.Rect(0, 0, W, H, ground);
			const std::vector<Page>& pages = Pages(Id::Index);
			std::vector<std::string> labels;
			for (const Page page : pages)
			{
				const size_t number = page == Page::Library ? (l.library_complete ? l.library_count : 0) : page == Page::Favorites ? l.favorite_count : 0;
				labels.push_back(number ? std::string(PageName(page)) + " " + std::to_string(number) : PageName(page));
			}
			float size = 30.0f, gap = 48.0f;
			for (int attempt = 0; attempt < 4; attempt++)
			{
				float total = 172 + 48;
				for (const std::string& label : labels)
					total += c.Width(label, size, true) + gap;
				if (total < W - 96 - 130)
					break;
				gap = attempt == 0 ? 38.0f : gap;
				size -= attempt == 0 ? 0.0f : 2.0f;
			}
			c.Button(Key::L1, 116, 74, white, ground);
			float x = 172;
			for (size_t i = 0; i < pages.size(); i++)
			{
				const bool on = pages[i] == l.page;
				const float w = c.Width(labels[i], size, true);
				if (on)
					c.Rect(x - 16, 44, w + 32, 60, white, 4);
				c.Text(labels[i], x, 85, size, on ? Rgb(t.on_accent) : white, on ? Bold : Plain);
				x += w + gap;
			}
			c.Button(Key::R1, x, 74, white, ground);
			c.Text(Clock(l.minutes), W - 96, 85, 30, white, Right | Bold);

			if (l.page == Page::Settings)
			{
				if (l.settings && !l.settings->game)
				{
					DrawSettingsList(c, t, *l.settings, 96, 170, W - 192, 806);
					std::vector<Hint> hints = SettingsHints(*l.settings);
					hints.push_back({Key::Circle, "Back"});
					c.Hints(hints, 96, 1024, white, ground);
				}
				return;
			}
			const Game* game = Selected(l);
			if (l.page == Page::Disc)
			{
				if (IsGame(game))
					DrawDisc(c, *game, 560, 500, 270, l.copying ? static_cast<float>(std::fmod(s.time * 2.0, 2.0 * Pi)) : 0.5f, l.copying);
				else
					c.Ring(560, 500, 268, Rgb(0x7fa6f2), 5);
				if (l.copying)
				{
					s.live = true;
					c.Arc(560, 500, 288, -Pi / 2, -Pi / 2 + 2 * Pi * l.copy_progress, white, 14);
				}
				const std::vector<std::string> rows = c.Wrap(DiscLine(l, game), 30, true, 920);
				for (size_t i = 0; i < rows.size() && i < 3; i++)
					c.Text(rows[i], 580, 852 + static_cast<float>(i) * 42, 30, white, Center | Bold);
				c.Hints(DiscHints(l, game), 96, 1024, white, ground);
			}
			else if (!IsGame(game))
			{
				c.Text(EmptyTitle(l.page), 200, 420, 50, white, Bold);
				c.Para(EmptyLine(l), 200, 474, 30, mute, 860);
				c.Hints({{Key::Touchpad, "Look for new games"}}, 96, 1024, white, ground);
			}
			else
			{
				const Games& games = *l.games;
				const size_t selected = std::min(l.selected, games.size() - 1);
				constexpr int rows = 12;
				constexpr float row_h = 68, top = 150;
				const float last = std::max(0.0f, static_cast<float>(games.size()) - rows);
				const float first = EaseList(MoveList, std::min(last, std::max(0.0f, static_cast<float>(selected) - 5.0f)), 20.0f, 14.0f, 4.0f);
				const bool sorted = l.page != Page::Recent;
				// Letter rail: where you are in the alphabet.
				bool have[27] = {};
				const auto slot = [](char letter) { return letter == '#' ? 0 : letter - 'A' + 1; };
				for (const Game& entry : games)
					have[slot(LetterOf(entry.title))] = true;
				const int here = slot(LetterOf(game->title));
				for (int i = 0; i < 27; i++)
				{
					const float y = top + 6 + static_cast<float>(i) * (rows * row_h - 10) / 27.0f;
					const bool on = i == here;
					if (on)
						c.Rect(84, y - 2, 46, 32, white, 4);
					c.Text(std::string(1, i == 0 ? '#' : static_cast<char>('A' + i - 1)), 107, y + 23, 24,
						on ? Rgb(t.on_accent) : have[i] ? white : Rgb(0x5e8be6), Center | (on ? Bold : Plain));
				}
				c.PushClip(150, top, 960, rows * row_h);
				for (size_t i = static_cast<size_t>(std::max(0.0f, std::floor(first))); i < games.size(); i++)
				{
					const Game& entry = games[i];
					const float y = top + (static_cast<float>(i) - first) * row_h;
					if (y > top + rows * row_h)
						break;
					const bool on = i == selected;
					if (on)
						c.Rect(150, y + 2, 950, row_h - 4, white, 4);
					else if (i && sorted && i - 1 != selected && LetterOf(games[i - 1].title) != LetterOf(entry.title))
						c.Rect(174, y, 902, 2, IM_COL32(255, 255, 255, 71));
					c.Text(entry.title, 174, y + 45, 32, on ? Rgb(t.on_accent) : white, on ? Bold : Plain, entry.last.empty() ? 840 : 610);
					c.Text(entry.last, 1040, y + 44, 25, on ? Rgb(0x2f5dc0) : mute, Right);
					if (entry.favorite)
						DrawIcon(c, Icon::Heart, 1070, y + 34, 13, on ? Rgb(0xe0344e) : white, white);
				}
				c.PopClip();
				std::vector<Hint> hints = GameHints(*game);
				hints.push_back({Key::LeftRight, "Page"});
				hints.push_back({Key::L2, ""});
				hints.push_back({Key::R2, "Letter"});
				c.Hints(hints, 96, 1024, white, ground);
			}

			c.Rect(1150, 150, 674, 816, Rgb(t.panel), 6);
			if (!IsGame(game))
			{
				if (l.page == Page::Disc)
					c.Para("Put a PS2 disc in the PS4. The game appears here with its cover and settings.", 1190, 220, 30, white, 594);
				return;
			}
			DrawCover(c, *game, 1190, 190, 210, 300, 300, 4);
			const float used = c.Para(game->title, 1430, 226, 38, white, 364, Bold, 1.15f, 4);
			c.Para(l.page == Page::Disc ? "Starts from the beginning" : PlayLine(*game), 1430, 236 + used, 26, mute, 364, Plain, 1.4f, 4);
			std::string slots;
			for (const Slot& save : game->saves)
				slots += (slots.empty() ? "Slot " : ", ") + std::to_string(save.number);
			const std::string own = game->own_settings ? std::to_string(game->own_settings) + " for this game" : "Same as all games";
			const std::pair<const char*, std::string> details[] = {{"Serial", game->serial.empty() ? "Unknown" : game->serial},
				{"Size", game->size.empty() ? "Unknown" : game->size},
				{"Stored", game->disc ? "On the disc" : game->network ? "On the network" : "On this PS4"},
				{"Save states", slots.empty() ? "None" : slots}, {"Settings", own}};
			for (int i = 0; i < 5; i++)
			{
				const float y = 546 + static_cast<float>(i) * 42;
				c.Text(details[i].first, 1190, y, 26, mute);
				c.Text(details[i].second, 1400, y, 26, i == 4 && game->own_settings ? Rgb(t.own) : white, Bold, 390);
			}
			Screenshot(c, *game, Art::Screenshot, 1190, 744, 292, 192, 4);
			Screenshot(c, *game, Art::Screenshot2, 1494, 744, 292, 192, 4);
		}

		// --- Crossbar: left and right for the kind, up and down for the game -------------------------------
		void CrossbarScene(Canvas& c, const Sky& sky, float hour)
		{
			const bool night = hour >= 21 || hour < 6;
			c.GradV(0, 0, W, H, Rgb(sky.top), Rgb(sky.low));
			if (night)
			{
				for (int i = 1; i < 60; i++)
				{
					const float a = static_cast<float>(i) * 0.61803f, b = static_cast<float>(i) * 0.75488f, d = static_cast<float>(i) * 0.569f;
					const float x = (a - std::floor(a)) * W, y = (b - std::floor(b)) * 660;
					// Not behind the greeting, the clock, the kinds and the list of games: there a star looks like a stray dot.
					if ((y > 56 && y < 124 && (x < 480 || x > W - 260)) || (y > 230 && x > 300 && x < 1220) || (y > 300 && y < 440))
						continue;
					c.Circle(x, y, 1.4f + (d - std::floor(d)) * 1.5f, IM_COL32(255, 255, 255, 153));
				}
			}
			const float part = night ? std::fmod(hour + 3.0f, 24.0f) / 9.0f : (hour - 6.0f) / 15.0f;
			const float sx = 800 + 760 * part, sy = 232 - std::sin(part * Pi) * 60;
			c.Circle(sx, sy, 128, Rgb(sky.sun, 0.12f));
			c.Circle(sx, sy, 92, Rgb(sky.sun, 0.16f));
			c.Circle(sx, sy, 58, Rgb(sky.sun, night ? 0.9f : 0.75f));
			const auto hills = [&](const ImVec2* ridge, int count, unsigned color) {
				const ImDrawListFlags flags = c.List()->Flags;
				c.List()->Flags &= ~ImDrawListFlags_AntiAliasedFill; // neighbours share their edges
				for (int i = 0; i + 1 < count; i++)
				{
					const ImVec2 points[] = {ridge[i], ridge[i + 1], ImVec2(ridge[i + 1].x, H), ImVec2(ridge[i].x, H)};
					c.Poly(points, 4, Rgb(color));
				}
				c.List()->Flags = flags;
				for (int i = 0; i + 1 < count; i++)
					c.Line(ridge[i].x, ridge[i].y, ridge[i + 1].x, ridge[i + 1].y, Rgb(color), 2);
			};
			constexpr ImVec2 far[] = {{0, 850}, {210, 770}, {430, 822}, {700, 720}, {960, 800}, {1210, 742}, {1500, 826}, {1740, 760}, {W, 806}};
			constexpr ImVec2 near_by[] = {{0, 960}, {300, 900}, {640, 952}, {980, 884}, {1330, 950}, {1640, 896}, {W, 944}};
			hills(far, 9, Mix(sky.low, sky.far, 0.8f));
			hills(near_by, 7, sky.near_by);
		}

		void DrawCrossbar(Canvas& c, const Launcher& l)
		{
			const float hour = HourOf(l.minutes);
			const Sky& sky = SkyAt(hour);
			const ImU32 white = Rgb(0xffffff), dark = Rgb(sky.near_by);
			CrossbarScene(c, sky, hour);
			c.Text(l.minutes < 0 ? "PS4SX2" : hour < 6 || hour >= 22 ? "Good night" : hour < 12 ? "Good morning" : hour < 18 ? "Good afternoon" : "Good evening",
				96, 104, 38, white);
			c.Text(Clock(l.minutes), W - 96, 104, 38, white, Right);
			constexpr float ax = 430, ay = 372;
			const std::vector<Page>& pages = Pages(Id::Crossbar);
			const size_t category = static_cast<size_t>(std::find(pages.begin(), pages.end(), l.page) - pages.begin());
			const float across = Ease(MoveCategory, static_cast<float>(category), 15.0f);

			// Column: earlier items above the row of categories, later ones below it.
			const auto row = [&](float d, const std::string& title, const std::string& sub, const Game* game, bool value) {
				const float q = std::min(1.0f, std::fabs(d)), big = 1.0f - q;
				const float y = d >= 0 ? 622 + d * 92 + std::min(1.0f, d) * 90 : 622 + d * 346;
				if (y > 930 || d < -1.6f)
					return;
				const bool main = big > 0.5f;
				FadeScope fade(c, d < 0 ? 1.0f + d * 1.6f : 1.0f - std::max(0.0f, d - 1.0f) * 0.14f);
				const float cw = 58 + big * 110, ch = cw * 1.43f;
				if (game)
				{
					if (main)
						c.Shadow(ax - cw / 2, y - ch / 2 + 6, cw, ch, 0.5f, 26);
					// The small covers use a small picture, so they stay calm while they move.
					DrawCover(c, *game, ax - cw / 2, y - ch / 2, cw, ch, main ? 300 : 120, 5);
				}
				const float tx = ax + 64 + big * 56, ty = y + (main ? 2 : 11), size = main ? 44.0f : 32.0f, wanted = 30 + big * 14;
				const int first = c.Mark();
				c.Text(title, tx, ty, size, white, main ? Bold : Plain, main ? 690 : 640);
				c.ZoomSince(first, tx, ty, wanted / size);
				if (main && !sub.empty())
				{
					if (value)
						c.Value(sub, ax + 120, y + 48, 28, Rgb(0xe3eaf6), Plain, 690);
					else
						c.Text(sub, ax + 120, y + 48, 26, Rgb(0xe3eaf6), Plain, 690);
				}
				if (game && game->favorite && main)
					DrawIcon(c, Icon::Heart, ax + 134, y - 62, 14, Rgb(0xff8296), white);
			};

			const Game* game = Selected(l);
			std::vector<Hint> hints;
			if (l.page == Page::Settings)
			{
				if (l.settings && !l.settings->game && !l.settings->rows.empty())
				{
					const Settings& settings = *l.settings;
					const size_t selected = std::min(settings.selected, settings.rows.size() - 1);
					const float at = EaseList(MoveList, static_cast<float>(selected), 16.0f, 10.0f, 3.0f);
					for (size_t i = 0; i < settings.rows.size(); i++)
					{
						const float d = static_cast<float>(i) - at;
						if (std::fabs(d) < 6.0f)
							row(d, settings.rows[i].label, i == selected ? settings.rows[i].value : "", nullptr,
								l.settings_inside && settings.rows[i].kind == SettingRow::Kind::Option);
					}
					const SettingRow& current = settings.rows[selected];
					c.Rect(1240, 476, 584, 438, IM_COL32(8, 16, 38, 140), 16);
					const float used = c.Para(current.description, 1280, 534, 26, white, 504, Plain, 1.4f, 7);
					if (current.default_choice >= 0 && static_cast<size_t>(current.default_choice) < current.choices.size())
						c.Text("Default: " + current.choices[static_cast<size_t>(current.default_choice)], 1280, 560 + used, 26, Rgb(0xc9d5ea), Plain, 504);
					if (l.settings_inside)
					{
						hints = SettingsHints(settings);
						hints.push_back({Key::Circle, "Done"});
					}
					else
						hints = {{Key::Cross, current.kind == SettingRow::Kind::Action ? "Choose" : "Change"}, {Key::L2, ""}, {Key::R2, "Next group"}};
				}
			}
			else if (l.page == Page::Disc)
			{
				row(0, game ? game->title : "No disc in the drive", "", IsGame(game) ? game : nullptr, false);
				c.Para(DiscLine(l, game), ax + 120, 670, 26, Rgb(0xe3eaf6), 660, Plain, 1.35f, 4);
				if (IsGame(game))
				{
					DrawDisc(c, *game, 1530, 640, 200, l.copying ? static_cast<float>(std::fmod(s.time * 2.0, 2.0 * Pi)) : 0.4f, l.copying);
					if (l.copying)
					{
						s.live = true;
						c.Arc(1530, 640, 212, -Pi / 2, -Pi / 2 + 2 * Pi * l.copy_progress, white, 10);
					}
				}
				else
					c.Ring(1530, 640, 200, IM_COL32(255, 255, 255, 128), 4);
				hints = DiscHints(l, game);
			}
			else if (!IsGame(game))
			{
				row(0, EmptyTitle(l.page), "", nullptr, false);
				c.Para(EmptyLine(l), ax + 120, 670, 26, Rgb(0xe3eaf6), 900, Plain, 1.35f, 4);
				hints = {{Key::Touchpad, "Look for new games"}};
			}
			else
			{
				const Games& games = *l.games;
				const size_t selected = std::min(l.selected, games.size() - 1);
				const float at = EaseList(MoveList, static_cast<float>(selected), 16.0f, 10.0f, 3.0f);
				for (int i = std::max(0, static_cast<int>(std::floor(at)) - 2); i < std::min(static_cast<int>(games.size()), static_cast<int>(at) + 6); i++)
				{
					const Game& entry = games[static_cast<size_t>(i)];
					row(static_cast<float>(i) - at, entry.title, PlayLine(entry), &entry, false);
				}
				c.Shadow(1240, 486, 584, 438, 0.5f, 40);
				Screenshot(c, *game, Art::Screenshot, 1240, 476, 584, 438, 14);
				c.Text(std::to_string(selected + 1) + " of " + std::to_string(games.size()), 1824, 962, 26, white, Right);
				hints = GameHints(*game);
				hints.push_back({Key::L2, ""});
				hints.push_back({Key::R2, "Next letter"});
			}

			const auto icon_of = [](Page page) {
				switch (page)
				{
					case Page::Settings: return Icon::Gear;
					case Page::Disc: return Icon::Disc;
					case Page::Favorites: return Icon::Heart;
					case Page::Recent: return Icon::Clock;
					case Page::Network: return Icon::Network;
					default: return Icon::Grid;
				}
			};
			const unsigned behind = Mix(sky.top, sky.low, 0.35f);
			for (size_t i = 0; i < pages.size(); i++)
			{
				const float d = static_cast<float>(i) - across, x = ax + d * 216, on = std::max(0.0f, 1.0f - std::fabs(d));
				if (x < -80 || x > W + 80)
					continue;
				DrawIcon(c, icon_of(pages[i]), x, ay, 30 + on * 16, Rgb(Mix(behind, 0xffffff, 0.62f + 0.38f * on)), Rgb(behind));
				if (on > 0.5f)
					c.Text(PageName(pages[i]), x, ay + 90, 28, white, Center | Bold);
			}
			c.Hints(hints, 96, 1024, white, dark);
		}

		Game PauseGame(const Pause& pause)
		{
			Game game;
			game.title = pause.title;
			game.serial = pause.serial;
			game.cover = pause.cover;
			game.path = "running";
			return game;
		}
		bool IsSlotRow(unsigned row) { return row == RowSaveState || row == RowLoadState; }
		std::vector<Hint> PauseHints(const Pause& p)
		{
			std::vector<Hint> hints = {{Key::Cross, p.row == RowSaveState ? "Save" : p.row == RowLoadState ? "Load" : "Choose"}};
			if (!p.values[p.row].empty())
				hints.push_back({Key::LeftRight, IsSlotRow(p.row) ? "Slot" : "Change"});
			if (IsSlotRow(p.row))
				hints.push_back({Key::Square, "Delete"});
			hints.push_back({Key::Circle, "Resume"});
			return hints;
		}

		// The rows Save state and Load state: the picture of the chosen slot in the place x, y, w, h, with its number.
		// over_game: the paused game is already there and stays when the slot is empty.
		void DrawSlotPicture(Canvas& c, const Pause& p, float x, float y, float w, float h, bool over_game)
		{
			const unsigned slot = std::min(std::max(p.row == RowSaveState ? p.save_slot : p.load_slot, 1u), 5u);
			const std::string &when = p.slots[slot - 1], &picture = p.slot_pictures[slot - 1];
			const std::string shown = std::to_string(slot) + picture;
			if (s.slot_shown != shown)
			{
				s.slot_shown = shown;
				Restart(MoveSlot, 0.0f);
			}
			ImTextureData* const texture = when.empty() || picture.empty() ? nullptr : GetPicture(Art::SaveState, picture, 0);
			const bool waiting = !texture && !when.empty() && !picture.empty() && s.live;
			const float in = waiting ? s.motion[MoveSlot] : Ease(MoveSlot, 1.0f, 14.0f);
			if (!over_game)
				c.Rect(x, y, w, h, Rgb(0x10141c));
			if (!when.empty())
			{
				if (over_game)
					c.Rect(x, y, w, h, Rgb(0x10141c, in));
				if (texture)
					c.Image(texture, x, y, w, h, in, 0, false);
				else if (!waiting)
					c.Text("This save state has no picture", x + w * 0.5f, y + h * 0.5f, 30, Rgb(0xc6cedb), Center, w - 40);
			}
			c.GradV(x, y + h - 170, w, 170, Rgb(0x000000, 0.0f), Rgb(0x000000, 0.82f));
			c.Rect(x + 24, y + h - 92, 68, 68, Rgb(0xffffff), 12);
			c.Text(std::to_string(slot), x + 58, y + h - 41, 48, Rgb(0x141821), Center | Bold);
			c.Text(when.empty() ? "Empty" : "Saved " + when, x + 114, y + h - 46, 36, Rgb(0xffffff), Bold, w - 138);
		}
		// All five slots, the chosen one with a frame. 884 wide, 128 high.
		void DrawSlotRow(Canvas& c, const Pause& p, float left, float y)
		{
			const ImU32 white = Rgb(0xffffff), dark = Rgb(0x141821), soft = Rgb(0xc6cedb);
			const unsigned chosen = p.row == RowSaveState ? p.save_slot : p.load_slot;
			for (unsigned i = 1; i <= 5; i++)
			{
				const float x = left + static_cast<float>(i - 1) * 180;
				const bool on = i == chosen, used = !p.slots[i - 1].empty();
				const std::string when = used ? p.slots[i - 1] : "Empty";
				ImTextureData* const picture = used ? GetPicture(Art::SaveState, p.slot_pictures[i - 1], 128) : nullptr;
				if (on)
					c.Rect(x - 6, y - 6, 176, 140, white, 14);
				c.Rect(x, y, 164, 128, on ? white : Rgb(0x2b3240, used ? 1.0f : 0.75f), 10);
				if (!picture)
				{
					c.Text(std::to_string(i), x + 82, y + 66, 50, on ? dark : used ? white : Rgb(0x8f9aab), Center | Bold);
					c.Text(when, x + 82, y + 108, 24, on ? dark : soft, Center, 156);
					continue;
				}
				c.Image(picture, x, y, 164, 128, 1.0f, 10);
				c.GradV(x, y + 62, 164, 58, Rgb(0x000000, 0.0f), Rgb(0x000000, 0.85f));
				c.Rect(x, y + 119, 164, 9, Rgb(0x000000, 0.85f));
				c.Rect(x + 8, y + 8, 40, 40, on ? white : Rgb(0x141821, 0.85f), 8);
				c.Text(std::to_string(i), x + 28, y + 38, 30, on ? dark : white, Center | Bold);
				c.Text(when, x + 82, y + 118, 24, white, Center, 156);
			}
		}

		// Library: the save states of the chosen game, to start it from one of them.
		void DrawSaveStates(Canvas& c, const Look& t, const Launcher& l)
		{
			const Game* game = Selected(l);
			Pause p;
			p.row = RowLoadState;
			p.load_slot = l.slot_choice;
			std::copy(std::begin(l.slots), std::end(l.slots), std::begin(p.slots));
			std::copy(std::begin(l.slot_pictures), std::end(l.slot_pictures), std::begin(p.slot_pictures));
			c.Rect(0, 0, W, H, IM_COL32(6, 9, 16, 150));
			c.Shadow(470, 40, 980, 1000, 0.6f, 40);
			c.Rect(470, 40, 980, 1000, Rgb(t.ground), t.r * 2);
			c.Text(game ? game->title : std::string(), 518, 112, 42, Rgb(t.ink), Bold, 884);
			c.Text("Choose where to start", 518, 154, 27, Rgb(t.mute));
			DrawSlotPicture(c, p, 518, 184, 884, 610, false);
			DrawSlotRow(c, p, 518, 820);
			c.Hints({{Key::Cross, "Start here"}, {Key::LeftRight, "Slot"}, {Key::Triangle, "From the beginning"}, {Key::Circle, "Back"}},
				518, 998, Rgb(t.ink), Rgb(t.ground));
		}

		// The page around the card; the game picture itself is already on screen underneath.
		void AroundCard(Canvas& c, const float card[4], const Game& game)
		{
			const float x = card[0], y = card[1], w = card[2], h = card[3];
			const float parts[4][4] = {{0, 0, W, y}, {0, y + h, W, H - y - h}, {0, y, x, h}, {x + w, y, W - x - w, h}};
			for (const auto& part : parts)
			{
				if (part[2] <= 0 || part[3] <= 0)
					continue;
				c.PushClip(part[0], part[1], part[2], part[3]);
				c.Rect(0, 0, W, H, Rgb(0x141821));
				if (ImTextureData* art = GetPicture(Art::Background, game.serial, 0))
					c.Image(art, 0, 0, W, H);
				else
					Backdrop(c, game.title, 0, 0, W, H);
				c.Rect(0, 0, W, H, Rgb(0x0c0f18, 0.74f));
				c.Shadow(x, y, w, h, 0.7f, 46);
				c.PopClip();
			}
		}

		void DrawStagePause(Canvas& c, const Pause& p)
		{
			const Game game = PauseGame(p);
			const ImU32 white = Rgb(0xffffff), dark = Rgb(0x141821), soft = Rgb(0xc6cedb);
			float card[4] = {s.card_x, s.card_y, s.card_w, s.card_h};
			const bool live_card = s.card;
			if (!live_card)
			{
				card[0] = 940;
				card[1] = 130;
				card[2] = 880;
				card[3] = 660;
				Ease(MovePause, 1.0f, 12.0f);
			}
			AroundCard(c, card, game);
			if (!live_card)
				Screenshot(c, game, Art::Screenshot, card[0], card[1], card[2], card[3], 0);
			if (IsSlotRow(p.row))
				DrawSlotPicture(c, p, card[0], card[1], card[2], card[3], true);
			else
				s.slot_shown.clear();
			FadeScope fade(c, s.motion[MovePause]);
			c.Text(p.title, 96, 176, 44, white, Bold, 780);
			c.Text("Paused", 96, 222, 28, soft);
			for (unsigned i = 0; i < PauseRowCount; i++)
			{
				const unsigned row = PauseOrder[i];
				const float y = 256 + static_cast<float>(i) * 74;
				const bool on = row == p.row;
				if (on)
					c.Rect(80, y, 790, 68, white, 12);
				c.Text(PauseNames[row], 108, y + 45, 31, on ? dark : white, on ? Bold : Plain);
				const std::string& value = p.values[row];
				if (value.empty())
					continue;
				if (on)
					c.Value(value, 846, y + 44, 26, dark, Right, 480);
				else
					c.Text(value, 846, y + 44, 26, soft, Right, 480);
			}
			if (IsSlotRow(p.row))
				DrawSlotRow(c, p, 940, 822);
			c.Text(p.status, 96, 962, 26, Rgb(StageLook.own), Bold, 1728);
			c.Hints(PauseHints(p), 96, 1024, white, dark);
		}

		void DrawIndexPause(Canvas& c, const Pause& p)
		{
			const Look& t = IndexLook;
			const ImU32 white = Rgb(0xffffff), ground = Rgb(t.ground);
			const float x = -700 * (1.0f - Ease(MovePause, 1.0f, 14.0f));
			if (IsSlotRow(p.row))
			{
				c.Rect(700 + x, 0, W - 700 - x, H, Rgb(0x000000, 0.72f));
				DrawSlotPicture(c, p, 870, 130, 880, 660, false);
				DrawSlotRow(c, p, 870, 822);
			}
			else
				s.slot_shown.clear();
			c.Rect(x, 0, 700, H, ground);
			c.Text(p.title, x + 64, 96, 38, white, Bold, 580);
			c.Text("Paused", x + 64, 138, 26, Rgb(t.mute));
			for (unsigned i = 0; i < PauseRowCount; i++)
			{
				const unsigned row = PauseOrder[i];
				const float y = 170 + static_cast<float>(i) * 84;
				const bool on = row == p.row;
				const std::string& value = p.values[row];
				if (on)
					c.Rect(x + 40, y, 620, 80, white, 4);
				c.Text(PauseNames[row], x + 64, y + (value.empty() ? 50 : 36), 30, on ? Rgb(t.on_accent) : white, on ? Bold : Plain);
				if (value.empty())
					continue;
				if (on)
					c.Value(value, x + 64, y + 68, 25, Rgb(0x2f5dc0), Plain, 570);
				else
					c.Text(value, x + 64, y + 68, 25, Rgb(t.mute), Plain, 570);
			}
			c.Para(p.status, x + 64, 964, 24, Rgb(t.own), 590, Plain, 1.25f, 2);
			c.Hints(PauseHints(p), x + 64, 1036, white, ground);
		}

		void DrawCrossbarPause(Canvas& c, const Pause& p)
		{
			const ImU32 white = Rgb(0xffffff), dark = Rgb(0x15264a);
			const float open = Ease(MovePause, 1.0f, 12.0f), at = Ease(MovePauseRow, static_cast<float>(PausePlace(p.row)), 16.0f);
			c.Rect(0, 0, W, H, Rgb(0x081028, 0.45f * open));
			c.GradH(0, 0, 1300, H, Rgb(0x081028, 0.86f * open), Rgb(0x081028, 0.0f));
			FadeScope fade(c, open);
			c.Text(p.title, 96, 104, 38, white, Plain, 1300);
			if (IsSlotRow(p.row))
			{
				DrawSlotPicture(c, p, 940, 130, 880, 660, false);
				DrawSlotRow(c, p, 940, 822);
			}
			else
				s.slot_shown.clear();
			for (unsigned i = 0; i < PauseRowCount; i++)
			{
				const unsigned row = PauseOrder[i];
				const float d = static_cast<float>(i) - at;
				const float y = 520 + d * 92 + (d < 0 ? -1.0f : 1.0f) * std::min(1.0f, std::fabs(d)) * 34;
				if (y < 170 || y > 900)
					continue;
				const float on = std::max(0.0f, 1.0f - std::fabs(d));
				const bool main = on > 0.5f;
				FadeScope part(c, main ? 1.0f : 0.7f);
				DrawIcon(c, PauseIcons[row], 190, y, 22 + on * 16, white, dark);
				const std::string& value = p.values[row];
				const float ty = y + (main && !value.empty() ? -4 : 12), size = main ? 44.0f : 32.0f;
				const int first = c.Mark();
				c.Text(PauseNames[row], 270, ty, size, white, main ? Bold : Plain);
				c.ZoomSince(first, 270, ty, (32 + on * 12) / size);
				if (main && !value.empty())
					c.Value(value, 270, y + 40, 27, Rgb(0xe3eaf6), Plain, 900);
			}
			c.Text(p.status, 96, 966, 26, Rgb(0xffd166), Bold, 1728);
			c.Hints(PauseHints(p), 96, 1024, white, dark);
		}
	} // namespace

	// --- Entry points -----------------------------------------------------------------------------------
	unsigned LoadFonts(const char* folder, FileExists exists)
	{
		constexpr const char* families[3] = {"Figtree", "Archivo", "Lexend"};
		// These have no Cyrillic or Greek: the menu font fills in the characters they miss.
		const std::string fallback = std::string(folder) + "/Gontserrat-Regular.ttf";
		const bool has_fallback = exists(fallback.c_str());
		unsigned loaded = 0;
		for (int i = 0; i < 3; i++)
		{
			const auto load = [&](const char* weight) -> ImFont* {
				const std::string path = std::string(folder) + "/" + families[i] + "-" + weight + ".ttf";
				ImFont* font = exists(path.c_str()) ? ImGui::GetIO().Fonts->AddFontFromFileTTF(path.c_str(), 32.0f) : nullptr;
				loaded += font ? 1 : 0;
				if (font && has_fallback)
				{
					ImFontConfig config;
					config.MergeMode = true;
					config.DstFont = font;
					ImGui::GetIO().Fonts->AddFontFromFileTTF(fallback.c_str(), 32.0f, &config);
				}
				return font;
			};
			s.faces[i].regular = load("Regular");
			s.faces[i].bold = s.faces[i].regular ? load("Bold") : nullptr;
		}
		return loaded;
	}

	void SetArtSource(ArtSource* source) { s.source = source; }

	void SetTime(double seconds)
	{
		// The first frame after a pause must not jump.
		s.dt = static_cast<float>(std::min(std::max(seconds - s.time, 0.0), 0.05));
		s.time = seconds;
	}

	void DrawLauncher(const Launcher& l)
	{
		BeginFrame(l.theme);
		if (l.page != s.page)
		{
			s.page = l.page;
			s.moving[MoveList] = s.moving[MoveSettings] = false;
		}
		const bool panel = l.settings && l.settings->game;
		if (!panel)
			s.moving[MovePanel] = false;
		s.moving[MovePause] = false;
		Canvas c = MakeCanvas(l.theme);
		if (l.theme == Id::Stage)
			DrawStage(c, l);
		else if (l.theme == Id::Index)
			DrawIndex(c, l);
		else
			DrawCrossbar(c, l);
		const Look look = LookOf(l.theme, l.minutes);
		if (panel)
		{
			const Game* game = Selected(l);
			DrawPanel(c, look, *l.settings, game ? *game : Game{});
		}
		else if (l.theme != Id::Index)
			DrawLetter(c, look, l);
		// Stage has the game's title and "Continues from slot 2" where the message goes in the other themes.
		const float toast_y = l.theme == Id::Stage ? 128.0f : 884.0f;
		if (l.settings)
			DrawToast(c, look, l.settings->status, false);
		else if (!l.connected)
			DrawToast(c, look, "Connect a controller to choose a game", true, toast_y);
		else
			DrawToast(c, look, l.page == Page::Disc && !panel ? std::string() : l.status, l.busy, toast_y);
		if (l.slot_choice != 0)
			DrawSaveStates(c, look, l);
		else
			s.slot_shown.clear();
		if (l.exit_dialog)
			DrawExit(c, look, l.exit_confirm);
	}

	bool PlacePausedGame(Id theme, float rect[4])
	{
		const ImVec2 display = ImGui::GetIO().DisplaySize;
		if (theme != Id::Stage || rect[2] - rect[0] < 16.0f || rect[3] - rect[1] < 16.0f)
		{
			s.card = false;
			return false;
		}
		const float scale = std::max(0.1f, std::min(display.x / W, display.y / H));
		const float ox = (display.x - W * scale) * 0.5f, oy = (display.y - H * scale) * 0.5f;
		if (!s.moving[MovePause])
			Restart(MovePause, 0.0f);
		const float e = Ease(MovePause, 1.0f, 12.0f);
		const float gw = rect[2] - rect[0], gh = rect[3] - rect[1];
		const float k = std::min(880.0f * scale / gw, 660.0f * scale / gh);
		const float x = ox + 1820.0f * scale - gw * k, y = oy + 130.0f * scale;
		// Whole pixels, so the page drawn around the picture meets it exactly.
		const float to[4] = {x, y, x + gw * k, y + gh * k};
		for (int i = 0; i < 4; i++)
			rect[i] = std::round(rect[i] + (to[i] - rect[i]) * e);
		s.card = true;
		s.card_x = (rect[0] - ox) / scale;
		s.card_y = (rect[1] - oy) / scale;
		s.card_w = (rect[2] - rect[0]) / scale;
		s.card_h = (rect[3] - rect[1]) / scale;
		return true;
	}

	void DrawPause(const Pause& pause)
	{
		const bool live = s.live && s.card; // PlacePausedGame already moved the card for this frame
		BeginFrame(pause.theme);
		s.live = s.live || (live && s.motion[MovePause] < 1.0f);
		s.moving[MovePanel] = false;
		if (!s.moving[MovePause])
			Restart(MovePause, 0.0f);
		Canvas c = MakeCanvas(pause.theme);
		if (pause.theme == Id::Stage)
			DrawStagePause(c, pause);
		else if (pause.theme == Id::Index)
			DrawIndexPause(c, pause);
		else
			DrawCrossbarPause(c, pause);
	}

	void DrawPausedSettings(Id theme, const Pause& pause, const Settings& settings)
	{
		BeginFrame(theme);
		s.moving[MovePause] = false;
		s.card = false;
		Canvas c = MakeCanvas(theme);
		const Look look = LookOf(theme, pause.minutes);
		DrawPanel(c, look, settings, PauseGame(pause));
		DrawToast(c, look, settings.status, false);
	}

	void DrawLoading(const Loading& loading)
	{
		BeginFrame(loading.theme);
		Canvas c = MakeCanvas(loading.theme);
		const Game& game = loading.game;
		ImTextureData* art = GetPicture(Art::Background, game.serial, 0);
		if (art)
			c.Image(art, 0, 0, W, H);
		else if (game.title.empty())
			c.Rect(0, 0, W, H, Rgb(LookOf(loading.theme, -1).ground));
		else
			Backdrop(c, game.title, 0, 0, W, H);
		c.GradV(0, 420, W, 660, IM_COL32(6, 9, 16, 0), IM_COL32(6, 9, 16, 240));
		ImTextureData* logo = GetPicture(Art::Logo, game.serial, 0);
		if (logo)
		{
			// Bottom left, above the text.
			const float k = std::min(460.0f / static_cast<float>(logo->Width), 170.0f / static_cast<float>(logo->Height));
			const float w = static_cast<float>(logo->Width) * k, h = static_cast<float>(logo->Height) * k;
			c.Image(logo, 96, 870 - h, w, h);
		}
		else
			c.Text(game.title.empty() ? "PS4SX2" : game.title, 96, 850, 68, Rgb(0xffffff), Bold, 1700);
		c.Text(loading.status, 96, 940, 30, Rgb(0xdfe6ef), Plain, 1700);
		if (!loading.bar)
			return;
		c.Rect(96, 974, 900, 12, IM_COL32(255, 255, 255, 64), 6);
		c.Rect(96, 974, std::max(12.0f, 9.0f * static_cast<float>(std::min(loading.progress, 100u))), 12, Rgb(0xffffff), 6);
	}

	void RetryMissingArt()
	{
		for (auto it = s.pictures.begin(); it != s.pictures.end();)
			it = it->second.missing ? s.pictures.erase(it) : std::next(it);
	}

	bool Animating() { return s.live; }

	void ResetPause()
	{
		s.moving[MovePause] = s.moving[MovePauseRow] = s.moving[MovePanel] = s.moving[MoveSettings] = false;
		s.card = false;
		s.slot_shown.clear();
	}

	void ReleaseArt()
	{
		if (s.source)
			s.source->Forget();
		for (auto& [key, picture] : s.pictures)
			Drop(picture);
		s.pictures.clear();
		s.bytes = 0;
		if (s.shadow && s.source)
		{
			s.source->Destroy(s.shadow);
			s.shadow = nullptr;
		}
		s.has_backdrop = false;
		s.shown = s.previous = Game{};
		s.wanted.clear();
	}

	ImTextureData* SlotPicture(const std::string& name)
	{
		s.live = false;
		UpdatePictures();
		return GetPicture(Art::SaveState, name, 0);
	}

	unsigned ArtTextureCount()
	{
		unsigned count = 0;
		for (const auto& [key, picture] : s.pictures)
			count += picture.texture ? 1 : 0;
		return count;
	}
} // namespace PS4Theme
