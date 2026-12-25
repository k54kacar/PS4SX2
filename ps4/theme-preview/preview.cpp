// SPDX-License-Identifier: GPL-3.0+
// (AI-assisted) Draws the menu themes on a PC, with the same code the PS4 runs (ps4/vm/MenuThemes.cpp), and
// saves the screens as pictures. See README.md in this folder.
#include "MenuThemes.h"

#include "imgui.h"
#include "imgui_internal.h"
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <random>
#include <string>
#include <thread>
#include <vector>

// ImGui's configuration here names FreeType; like the PS4 build, use the bundled stb loader.
extern const ImFontLoader* ImFontAtlasGetFontLoaderForStbTruetype();
namespace ImGuiFreeType
{
	const ImFontLoader* GetFontLoader() { return ImFontAtlasGetFontLoaderForStbTruetype(); }
} // namespace ImGuiFreeType

using namespace PS4Theme;

namespace
{
	constexpr int Width = 1920, Height = 1080;
	std::string s_art, s_out;
	std::vector<unsigned char> s_screen(static_cast<size_t>(Width) * Height * 4);

	// --- PNG without compression -------------------------------------------------------------------
	void SavePng(const std::string& path, const std::vector<unsigned char>& rgba, int w, int h)
	{
		static unsigned table[256];
		if (!table[1])
		{
			for (unsigned n = 0; n < 256; n++)
			{
				unsigned c = n;
				for (int k = 0; k < 8; k++)
					c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
				table[n] = c;
			}
		}
		std::ofstream out(path, std::ios::binary);
		const auto be = [](unsigned v) { return std::string{char(v >> 24), char(v >> 16), char(v >> 8), char(v)}; };
		const auto chunk = [&](std::string body) {
			unsigned crc = ~0u;
			for (const char c : body)
				crc = table[(crc ^ static_cast<unsigned char>(c)) & 255] ^ (crc >> 8);
			out << be(static_cast<unsigned>(body.size()) - 4) << body << be(~crc);
		};
		out.write("\x89PNG\r\n\x1a\n", 8);
		chunk("IHDR" + be(w) + be(h) + std::string{8, 2, 0, 0, 0});
		std::string raw;
		for (int y = 0; y < h; y++)
		{
			raw += '\0';
			for (int x = 0; x < w; x++)
				raw.append(reinterpret_cast<const char*>(&rgba[(static_cast<size_t>(y) * w + x) * 4]), 3);
		}
		std::string z = "IDAT\x78\x01";
		unsigned a = 1, b = 0;
		for (const char c : raw)
		{
			a = (a + static_cast<unsigned char>(c)) % 65521;
			b = (b + a) % 65521;
		}
		for (size_t at = 0; at < raw.size(); at += 65535)
		{
			const unsigned n = static_cast<unsigned>(std::min<size_t>(65535, raw.size() - at));
			z += std::string{char(at + n >= raw.size()), char(n), char(n >> 8), char(~n), char(~n >> 8)};
			z.append(raw, at, n);
		}
		chunk(z + be((b << 16) | a));
		chunk("IEND");
	}

	// --- Pictures ------------------------------------------------------------------------------------
	class Files final : public ArtSource
	{
	public:
		void Request(ArtRequest request) override { m_queue.push_front(std::move(request)); }
		bool Take(ArtResult& result) override
		{
			if (m_queue.empty())
				return false;
			const ArtRequest request = std::move(m_queue.front());
			m_queue.pop_front();
			result = {};
			result.key = request.key;
			std::string file = request.file.substr(0, request.file.rfind('?'));
			if (request.kind != Art::Cover && request.kind != Art::SaveState)
			{
				const char* suffix = request.kind == Art::Background ? "_BG" : request.kind == Art::Logo ? "_LGO" :
				                     request.kind == Art::Screenshot ? "_SCR" : "_SCR2";
				file = s_art + "/" + request.serial + suffix + ".png";
			}
			int channels = 0;
			if (unsigned char* pixels = stbi_load(file.c_str(), &result.width, &result.height, &channels, 4))
			{
				result.pixels.assign(pixels, pixels + static_cast<size_t>(result.width) * result.height * 4);
				stbi_image_free(pixels);
				ScaleDown(result, request.height);
			}
			else
				result.width = result.height = 0;
			return true;
		}
		void Forget() override { m_queue.clear(); }
		void Destroy(ImTextureData* texture) override
		{
			ImGui::UnregisterUserTexture(texture);
			delete texture;
			destroyed++;
		}
		unsigned destroyed = 0;

	private:
		std::deque<ArtRequest> m_queue;
	};
	Files s_files;

	// --- Software renderer: what the Vulkan backend does with ImGui's triangles -------------------------
	struct Stats
	{
		int commands = 0, vertices = 0, textures = 0;
	};
	Stats Finish(bool draw)
	{
		ImGui::Render();
		ImDrawData* data = ImGui::GetDrawData();
		for (ImTextureData* texture : ImGui::GetPlatformIO().Textures)
		{
			if (texture->Status == ImTextureStatus_WantCreate || texture->Status == ImTextureStatus_WantUpdates)
			{
				texture->SetTexID(static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(texture)));
				texture->SetStatus(ImTextureStatus_OK);
			}
			else if (texture->Status == ImTextureStatus_WantDestroy)
			{
				texture->SetTexID(ImTextureID_Invalid);
				texture->SetStatus(ImTextureStatus_Destroyed);
			}
		}
		Stats stats;
		std::vector<ImTextureID> seen;
		struct Triangle
		{
			ImDrawVert v[3];
			const ImTextureData* texture;
			float clip[4];
		};
		std::vector<Triangle> triangles;
		for (const ImDrawList* list : data->CmdLists)
		{
			stats.vertices += list->VtxBuffer.Size;
			for (const ImDrawCmd& cmd : list->CmdBuffer)
			{
				if (!cmd.ElemCount)
					continue;
				stats.commands++;
				const ImTextureID id = cmd.GetTexID();
				if (std::find(seen.begin(), seen.end(), id) == seen.end())
					seen.push_back(id);
				if (!draw)
					continue;
				for (unsigned i = 0; i + 2 < cmd.ElemCount; i += 3)
				{
					Triangle t;
					for (int k = 0; k < 3; k++)
						t.v[k] = list->VtxBuffer[static_cast<int>(cmd.VtxOffset + list->IdxBuffer[static_cast<int>(cmd.IdxOffset + i + k)])];
					t.texture = reinterpret_cast<const ImTextureData*>(static_cast<uintptr_t>(id));
					std::memcpy(t.clip, &cmd.ClipRect, sizeof(t.clip));
					triangles.push_back(t);
				}
			}
		}
		stats.textures = static_cast<int>(seen.size());
		if (draw)
		{
			// Bands of the picture in parallel; within a band the order stays the same.
			const auto band = [&](int top, int bottom) {
				for (const Triangle& t : triangles)
				{
					const ImVec2 a = t.v[0].pos, b = t.v[1].pos, c = t.v[2].pos;
					const float area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
					if (std::fabs(area) < 1e-6f)
						continue;
					const int x0 = std::max({0, int(t.clip[0]), int(std::floor(std::min({a.x, b.x, c.x})))});
					const int x1 = std::min({Width, int(t.clip[2]), int(std::ceil(std::max({a.x, b.x, c.x})))});
					const int y0 = std::max({top, int(t.clip[1]), int(std::floor(std::min({a.y, b.y, c.y})))});
					const int y1 = std::min({bottom, int(t.clip[3]), int(std::ceil(std::max({a.y, b.y, c.y})))});
					// Pixels exactly on a shared edge belong to one triangle only.
					const auto owns = [&](ImVec2 p, ImVec2 q) {
						const float dx = area > 0 ? q.x - p.x : p.x - q.x, dy = area > 0 ? q.y - p.y : p.y - q.y;
						return dy < 0 || (dy == 0 && dx > 0);
					};
					const bool o0 = owns(b, c), o1 = owns(c, a), o2 = owns(a, b);
					for (int y = y0; y < y1; y++)
					{
						for (int x = x0; x < x1; x++)
						{
							const float px = x + 0.5f, py = y + 0.5f;
							const float w0 = ((b.x - px) * (c.y - py) - (b.y - py) * (c.x - px)) / area;
							const float w1 = ((c.x - px) * (a.y - py) - (c.y - py) * (a.x - px)) / area;
							const float w2 = ((a.x - px) * (b.y - py) - (a.y - py) * (b.x - px)) / area;
							if (w0 < 0 || w1 < 0 || w2 < 0 || (w0 == 0 && !o0) || (w1 == 0 && !o1) || (w2 == 0 && !o2))
								continue;
							float color[4];
							for (int k = 0; k < 4; k++)
								color[k] = (w0 * ((t.v[0].col >> (k * 8)) & 255) + w1 * ((t.v[1].col >> (k * 8)) & 255) + w2 * ((t.v[2].col >> (k * 8)) & 255)) / 255.0f;
							if (const ImTextureData* tex = t.texture)
							{
								const float u = (w0 * t.v[0].uv.x + w1 * t.v[1].uv.x + w2 * t.v[2].uv.x) * tex->Width - 0.5f;
								const float v = (w0 * t.v[0].uv.y + w1 * t.v[1].uv.y + w2 * t.v[2].uv.y) * tex->Height - 0.5f;
								const int ui = int(std::floor(u)), vi = int(std::floor(v));
								const float uf = u - ui, vf = v - vi;
								float texel[4] = {};
								for (int k = 0; k < 4; k++)
								{
									const int tx = std::min(std::max(ui + (k & 1), 0), tex->Width - 1), ty = std::min(std::max(vi + (k >> 1), 0), tex->Height - 1);
									const float f = (k & 1 ? uf : 1 - uf) * (k >> 1 ? vf : 1 - vf);
									const unsigned char* p = tex->Pixels + (static_cast<size_t>(ty) * tex->Width + tx) * tex->BytesPerPixel;
									for (int n = 0; n < 4; n++)
										texel[n] += f * (tex->BytesPerPixel == 4 ? p[n] : n == 3 ? p[0] : 255);
								}
								for (int k = 0; k < 4; k++)
									color[k] *= texel[k] / 255.0f;
							}
							unsigned char* out = &s_screen[(static_cast<size_t>(y) * Width + x) * 4];
							for (int k = 0; k < 3; k++)
								out[k] = static_cast<unsigned char>(std::min(255.0f, color[k] * 255.0f * color[3] + out[k] * (1 - color[3]) + 0.5f));
						}
					}
				}
			};
			const int count = std::max(1u, std::min(6u, std::thread::hardware_concurrency() / 2));
			std::vector<std::thread> threads;
			for (int i = 0; i < count; i++)
				threads.emplace_back(band, Height * i / count, Height * (i + 1) / count);
			for (std::thread& thread : threads)
				thread.join();
		}
		ImGui::NewFrame();
		return stats;
	}

	double s_now = 1.0;
	Stats s_worst;
	double s_worst_ms = 0.0;
	// Runs `frames` frames of 1/60 s and keeps the last one.
	template <typename F>
	void Shot(const std::string& name, int frames, F&& frame, const std::vector<unsigned char>* below = nullptr)
	{
		for (int i = 0; i < frames; i++)
		{
			s_now += 1.0 / 60.0;
			SetTime(s_now);
			const bool last = i == frames - 1 && !name.empty();
			if (last)
			{
				if (below)
					s_screen = *below;
				else
					std::fill(s_screen.begin(), s_screen.end(), static_cast<unsigned char>(0));
			}
			const auto start = std::chrono::steady_clock::now();
			frame();
			s_worst_ms = std::max(s_worst_ms, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
			const Stats stats = Finish(last);
			s_worst.commands = std::max(s_worst.commands, stats.commands);
			s_worst.vertices = std::max(s_worst.vertices, stats.vertices);
			s_worst.textures = std::max(s_worst.textures, stats.textures);
		}
		if (!name.empty())
		{
			SavePng(s_out + "/" + name + ".png", s_screen, Width, Height);
			std::printf("%s\n", name.c_str());
		}
	}

	bool Exists(const char* path) { return std::ifstream(path).good(); }

	std::shared_ptr<Settings> MakeSettings(bool game)
	{
		auto settings = std::make_shared<Settings>();
		settings->game = game;
		settings->game_title = "Silent Hill 2: Director's Cut";
		const auto add = [&](SettingRow::Kind kind, const char* label, std::vector<std::string> choices, int at, int standard, const char* text) {
			SettingRow row;
			row.kind = kind;
			row.label = label;
			row.choices = std::move(choices);
			row.choice = at;
			row.default_choice = standard;
			row.changed = at != standard;
			row.value = at >= 0 && at < static_cast<int>(row.choices.size()) ? row.choices[at] : "";
			row.description = text;
			settings->rows.push_back(row);
		};
		using K = SettingRow::Kind;
		add(K::Header, "Speed", {}, -1, -1, "");
		add(K::Option, "EE cycle rate", {"50%", "60%", "75%", "100% (accurate)", "130%", "180%", "300%"}, 3, 3,
			"How much work the emulated PS2 processor does per frame. Lower makes heavy games faster, but some games then run slow or break.");
		add(K::Option, "EE cycle skip", {"Off", "Mild", "Moderate", "Maximum"}, 1, 0, "Stronger than the cycle rate, and more games misbehave with it.");
		add(K::Option, "VU1 clamping", {"None (faster)", "Normal"}, 1, 1, "None is faster in games with a lot of 3D geometry, such as God of War II. Some games then show broken shapes.");
		add(K::Option, "Fast CDVD", {"Off", "On"}, 0, 0, "Shorter loading than a real PS2 drive. Some games hang with it.");
		add(K::Header, "Picture", {}, -1, -1, "");
		add(K::Option, "Internal resolution", {"1x native (480p)", "2x (about 720p)", "3x (about 1080p)"}, 1, 0, "Sharper 3D for more work on the graphics chip. 3x is experimental and meant for the PS4 Pro.");
		add(K::Option, "Aspect ratio", {"Stretch", "Auto", "4:3", "16:9", "10:7"}, 1, 1, "The shape of the picture on your TV. Auto follows the game and its widescreen patch.");
		add(K::Option, "Texture filtering", {"Nearest", "Bilinear (forced)", "Bilinear (PS2)", "Bilinear (not sprites)"}, 2, 2, "How textures are smoothed.");
		add(K::Header, "Menu", {}, -1, -1, "");
		add(K::Option, "Theme", {"Stage", "Index", "Crossbar", "Classic"}, 0, 0, "How the menu looks. Changes at once.");
		add(K::Header, "Patches", {}, -1, -1, "");
		add(K::Patch, "Widescreen 16:9", {"Off", "On"}, 0, 0, "Gives the game a real 16:9 picture.");
		add(K::Header, "Save states", {}, -1, -1, "");
		add(K::SaveState, "Slot 1", {}, -1, -1, "Cross starts the game from this save state. Press Square twice to delete it and its backup.");
		settings->rows.back().value = "3 h ago, 48 MB";
		add(K::Action, "Clear all settings for this game", {}, -1, -1, "The settings for all games apply again.");
		settings->selected = 2;
		return settings;
	}
} // namespace

int main(int argc, char** argv)
{
	if (argc < 5)
	{
		std::printf("preview <font.ttf> <art folder> <library.txt> <output folder> [fonts folder]\n");
		return 1;
	}
	s_art = argv[2];
	s_out = argv[4];
	ImGui::CreateContext();
	ImGuiIO& io = ImGui::GetIO();
	io.IniFilename = nullptr;
	io.DisplaySize = ImVec2(Width, Height);
	io.DeltaTime = 1.0f / 60.0f;
	io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures | ImGuiBackendFlags_RendererHasVtxOffset;
	io.FontDefault = io.Fonts->AddFontFromFileTTF(argv[1], 20.0f);
	std::printf("theme fonts: %u\n", argc > 5 ? LoadFonts(argv[5], Exists) : 0);
	SetArtSource(&s_files);
	ImGui::NewFrame();

	auto all = std::make_shared<Games>();
	{
		std::ifstream in(argv[3]);
		std::string line;
		while (std::getline(in, line))
		{
			while (!line.empty() && (line.back() == '\r' || line.back() == '\n'))
				line.pop_back();
			const size_t bar = line.find('|');
			if (bar == std::string::npos)
				continue;
			Game game;
			game.serial = line.substr(0, bar);
			game.title = line.substr(bar + 1);
			game.path = "smb://" + game.title;
			game.network = all->size() % 4 != 0;
			game.size = "3.4 GB";
			const std::string cover = s_art + "/" + game.serial + ".png";
			if (Exists(cover.c_str()))
				game.cover = cover;
			game.favorite = all->size() % 23 == 3;
			all->push_back(game);
		}
	}
	std::sort(all->begin(), all->end(), [](const Game& a, const Game& b) { return a.title < b.title; });
	auto recent = std::make_shared<Games>(), favorites = std::make_shared<Games>(), local = std::make_shared<Games>(), empty = std::make_shared<Games>(), disc = std::make_shared<Games>();
	const char* played[] = {"SLES_511.56", "SCES_533.58", "SLES_523.72", "SCES_533.26", "SCES_509.16", "SLES_524.45", "SLES_527.25"};
	const char* when[] = {"3 h ago", "yesterday", "2 days ago", "4 days ago", "6 days ago", "2 weeks ago", "3 weeks ago"};
	size_t last_played = 0;
	for (int i = 0; i < 7; i++)
	{
		for (size_t k = 0; k < all->size(); k++)
		{
			Game& game = (*all)[k];
			if (game.serial != played[i])
				continue;
			game.last = when[i];
			if (i < 3)
				game.saves = {{2, when[i]}, {1, "5 days ago"}};
			if (i == 0)
			{
				last_played = k;
				game.favorite = true;
				game.own_settings = 2;
			}
			recent->push_back(game);
		}
	}
	for (const Game& game : *all)
	{
		if (game.favorite)
			favorites->push_back(game);
		if (!game.network)
			local->push_back(game);
	}
	empty->push_back({});
	disc->push_back(recent->empty() ? all->front() : (*recent)[recent->size() / 2]);
	disc->front().disc = true;
	std::printf("games: %zu, covers missing: %d\n", all->size(), static_cast<int>(std::count_if(all->begin(), all->end(), [](const Game& g) { return g.cover.empty(); })));

	const auto page_games = [&](Page page) -> std::shared_ptr<const Games> {
		return page == Page::Library ? all : page == Page::Recent ? recent : page == Page::Favorites ? favorites :
		       page == Page::Local ? local : page == Page::Network ? all : page == Page::Disc ? disc : empty;
	};
	const auto launcher = [&](Id theme, Page page, size_t selected = 0) {
		Launcher l;
		l.theme = theme;
		l.page = page;
		l.games = page_games(page);
		l.selected = selected;
		l.library_count = all->size();
		l.favorite_count = favorites->size();
		l.minutes = 20 * 60 + 14;
		if (page == Page::Settings)
			l.settings = MakeSettings(false);
		return l;
	};
	// A paused game picture: 4:3 in the middle, bright, with a pattern that shows any crop or gap.
	const auto game_picture = [](const float r[4]) {
		std::vector<unsigned char> screen(static_cast<size_t>(Width) * Height * 4, 0);
		for (int y = int(r[1]); y < int(r[3]); y++)
		{
			for (int x = int(r[0]); x < int(r[2]); x++)
			{
				const float u = (x - r[0]) / (r[2] - r[0]), v = (y - r[1]) / (r[3] - r[1]);
				unsigned char* p = &screen[(static_cast<size_t>(y) * Width + x) * 4];
				const bool line = int(u * 16) % 2 == int(v * 12) % 2;
				p[0] = static_cast<unsigned char>(60 + 120 * u + (line ? 25 : 0));
				p[1] = static_cast<unsigned char>(120 + (line ? 25 : 0));
				p[2] = static_cast<unsigned char>(90 + 120 * v);
				if (u < 0.006f || v < 0.008f || u > 0.994f || v > 0.992f)
					p[0] = p[1] = p[2] = 255;
			}
		}
		return screen;
	};
	Pause pause;
	pause.title = "Silent Hill 2: Director's Cut";
	pause.serial = "SLES_511.56";
	pause.cover = s_art + "/SLES_511.56.png";
	pause.values[1] = "2x (about 720p)";
	pause.values[2] = "Auto";
	pause.values[3] = "Off";
	pause.values[4] = "Slot 2, 3 h ago";
	pause.values[5] = "Slot 2, 3 h ago";
	pause.save_slot = pause.load_slot = 2;
	pause.slots[0] = "5 days ago";
	pause.slots[1] = "3 h ago";
	pause.slots[3] = "9 days ago";
	pause.slot_pictures[1] = s_art + "/SLES_511.56_SCR.png?1"; // slot 4: saved without a picture
	pause.slot_pictures[0] = s_art + "/SLES_511.56_SCR2.png?1";
	pause.minutes = 20 * 60 + 14;

	const std::string only = argc > 6 ? argv[6] : "";
	for (const Id theme : {Id::Stage, Id::Index, Id::Crossbar})
	{
		const std::string name = Name(theme);
		if (!only.empty() && only != name && only != "all")
			continue;
		const auto show = [&](const std::string& file, const Launcher& l, int frames = 90) { Shot(name + "-" + file, frames, [&] { DrawLauncher(l); }); };
		show("1-recent", launcher(theme, Page::Recent));
		show("2-all", launcher(theme, Page::Library, last_played));
		{
			Launcher l = launcher(theme, Page::Library, last_played);
			l.selected += 1;
			show("3-moving", l, 5);
			l.selected = 120;
			l.letter_jumps = 1;
			show("4-jump", l, 12);
		}
		show("5-favorites", launcher(theme, Page::Favorites, 2));
		show("6-disc", launcher(theme, Page::Disc));
		{
			Launcher l = launcher(theme, Page::Disc);
			l.copying = true;
			l.copy_progress = 0.42f;
			l.status = "Copying the disc: 1.4 of 3.3 GB, 6.1 MB/s, about 5 min left. Square cancels.";
			show("7-copying", l);
			l.copying = false;
			l.games = empty;
			auto none = std::make_shared<Games>();
			Game message;
			message.title = "No disc in the drive";
			none->push_back(message);
			l.games = none;
			l.status = "Insert SCES-50295 (Dark Cloud) and press Cross again. In the drive: God of War II.";
			show("8-nodisc", l);
		}
		{
			Launcher l = launcher(theme, Page::Settings);
			l.settings_inside = true;
			show("9-settings", l);
			l = launcher(theme, Page::Recent);
			l.settings = MakeSettings(true);
			show("10-panel", l);
			{
				auto states = MakeSettings(true);
				for (size_t i = 0; i < states->rows.size(); i++)
				{
					if (states->rows[i].kind == SettingRow::Kind::SaveState)
						states->selected = i;
				}
				l.settings = states;
				show("22-panel-state", l);
			}
			l = launcher(theme, Page::Recent);
			l.slot_choice = 2;
			std::copy(std::begin(pause.slots), std::end(pause.slots), std::begin(l.slots));
			std::copy(std::begin(pause.slot_pictures), std::end(pause.slot_pictures), std::begin(l.slot_pictures));
			show("23-states", l);
			l.slot_choice = 4;
			show("24-states-no-picture", l);
			l = launcher(theme, Page::Recent);
			l.exit_dialog = true;
			show("11-exit", l);
			l = launcher(theme, Page::Favorites);
			l.games = empty;
			l.status = "Removed from favorites.";
			show("12-empty", l, 30);
			l = launcher(theme, theme == Id::Crossbar ? Page::Network : Page::Library, 40);
			l.minutes = 11 * 60 + 5;
			show("13-late-morning", l);
		}
		const std::pair<const char*, int> openings[] = {{"14-pause-opening", 7}, {"15-pause", 90}};
		for (const auto& step : openings)
		{
			ResetPause();
			pause.theme = theme;
			pause.row = 0;
			float rect[4] = {240, 0, 1680, 1080};
			// Each frame moves the picture first, like PresentCurrentFrame does.
			for (int i = 0; i < step.second; i++)
			{
				float moved[4] = {240, 0, 1680, 1080};
				s_now += 1.0 / 60.0;
				SetTime(s_now);
				PlacePausedGame(theme, moved);
				std::copy(moved, moved + 4, rect);
				DrawPause(pause);
				if (i == step.second - 1)
				{
					s_screen = game_picture(rect);
					Finish(true);
					SavePng(s_out + "/" + name + "-" + step.first + ".png", s_screen, Width, Height);
				}
				else
					Finish(false);
			}
		}
		const auto pause_shot = [&](const std::string& file, unsigned row, unsigned slot, float left, float right) {
			pause.row = row;
			pause.save_slot = pause.load_slot = slot;
			for (int i = 0; i < 60; i++)
			{
				float rect[4] = {left, 0, right, 1080};
				s_now += 1.0 / 60.0;
				SetTime(s_now);
				PlacePausedGame(theme, rect);
				DrawPause(pause);
				if (i == 59)
					s_screen = game_picture(rect);
				Finish(i == 59);
			}
			SavePng(s_out + "/" + name + "-" + file + ".png", s_screen, Width, Height);
		};
		pause_shot("19-pause-save", 4, 2, 240, 1680);
		pause_shot("20-pause-load-no-picture", 5, 4, 240, 1680);
		pause_shot("21-pause-save-empty", 4, 3, 240, 1680);
		pause.status = "Press Square again to delete slot 2.";
		pause_shot("16-pause-load-wide", 5, 2, 0, 1920);
		pause.status.clear();
		{
			const float rect[4] = {240, 0, 1680, 1080};
			const std::vector<unsigned char> below = game_picture(rect);
			auto settings = MakeSettings(true);
			settings->running = true;
			settings->selected = 14;
			Shot(name + "-17-pause-settings", 60, [&] { DrawPausedSettings(theme, pause, *settings); }, &below);
		}
		Loading loading;
		loading.theme = theme;
		loading.game = (*recent)[0];
		loading.status = "Loading slot 2, saved 3 h ago";
		loading.progress = 60;
		Shot(name + "-18-loading", 20, [&] { DrawLoading(loading); });
	}

	// Random use: every page, theme and dialog, with fast scrolling. Looks for crashes, runaway textures and
	// frames that ask for more drawing than the PS4 buffers hold.
	// The same for the pause menu: slots, pictures that are not there, themes, closing in between.
	if (only.empty() || only == "stress")
	{
		std::mt19937 random(20261226);
		const std::string found[] = {s_art + "/SLES_511.56_SCR.png", s_art + "/SLES_511.56_SCR2.png", s_art + "/none.bmp"};
		const unsigned before = s_files.destroyed;
		unsigned most = 0, version = 0;
		for (int i = 0; i < 4000; i++)
		{
			const unsigned dice = random() % 100;
			if (dice < 2)
				pause.theme = static_cast<Id>(random() % 3);
			else if (dice < 4)
			{
				ReleaseArt();
				ResetPause();
			}
			else if (dice < 12)
				pause.row = random() % PauseRowCount;
			else if (dice < 24)
				(random() % 2 ? pause.save_slot : pause.load_slot) = 1 + random() % 5;
			else if (dice < 28)
			{
				const unsigned slot = random() % 5, kind = random() % 5;
				pause.slots[slot] = kind == 0 ? "" : "just now";
				pause.slot_pictures[slot] = kind < 2 ? "" : found[kind - 2] + "?" + std::to_string(++version);
			}
			float rect[4] = {240, 0, 1680, 1080};
			s_now += 1.0 / 60.0;
			SetTime(s_now);
			PlacePausedGame(pause.theme, rect);
			DrawPause(pause);
			Finish(false);
			most = std::max(most, ArtTextureCount());
		}
		ReleaseArt();
		std::printf("pause stress: 4000 frames, at most %u pictures, %u freed, %u left\n", most, s_files.destroyed - before, ArtTextureCount());
	}
	if (only.empty() || only == "stress")
	{
		std::mt19937 random(20261224);
		s_worst = {};
		s_worst_ms = 0;
		unsigned most = 0;
		Launcher l = launcher(Id::Stage, Page::Recent);
		for (int i = 0; i < 6000; i++)
		{
			const unsigned dice = random() % 100;
			if (dice < 2)
				l.theme = static_cast<Id>(random() % 3);
			if (!HasPage(l.theme, l.page) || dice >= 97)
			{
				l.page = Pages(l.theme)[random() % Pages(l.theme).size()];
				l.games = page_games(l.page);
				l.selected = 0;
				l.settings = l.page == Page::Settings ? MakeSettings(false) : nullptr;
			}
			if (l.page == Page::Settings)
			{
				auto settings = std::make_shared<Settings>(*l.settings);
				settings->selected = random() % settings->rows.size();
				l.settings = settings;
			}
			else if (dice < 60)
				MoveInList(l.theme, static_cast<Direction>(random() % 4), l.games->size(), l.selected);
			else if (dice < 64)
			{
				l.selected = JumpLetter(l.games->size(), std::min(l.selected, l.games->size() - 1), dice & 1 ? 1 : -1,
					[&](size_t k) -> const std::string& { return (*l.games)[k].title; });
				l.letter_jumps++;
			}
			l.exit_dialog = dice == 70;
			if (dice >= 71 && dice < 78)
			{
				l.slot_choice = dice < 73 ? 0 : 1 + random() % 5;
				const unsigned slot = random() % 5, kind = random() % 4;
				l.slots[slot] = kind == 0 ? "" : "just now";
				l.slot_pictures[slot] = kind < 2 ? "" : s_art + (kind == 2 ? "/SLES_511.56_SCR.png?" : "/none.bmp?") + std::to_string(i);
			}
			Shot("", 1, [&] { DrawLauncher(l); });
			most = std::max(most, ArtTextureCount());
		}
		std::printf("stress: 6000 frames, most per frame: %d draw commands, %d vertices, %d textures; pictures held at most %u; slowest frame %.2f ms on this PC\n",
			s_worst.commands, s_worst.vertices, s_worst.textures, most, s_worst_ms);
	}
	ReleaseArt();
	std::printf("pictures left after release: %u\n", ArtTextureCount());
	return 0;
}
