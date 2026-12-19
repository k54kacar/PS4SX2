// SPDX-License-Identifier: GPL-3.0+
// (AI-assisted) PS4SX2 settings pages, see SettingsPS4.h. Needs proper testing on the console.
#include "SettingsPS4.h"

#include "GS/GS.h"
#include "Host.h"
#include "INISettingsInterface.h"
#include "MTGS.h"
#include "VMManager.h"
#include "common/Error.h"
#include "common/FileSystem.h"
#include "common/SettingsInterface.h"

#include "imgui.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

extern void ProbeLog(const char* format, ...);

namespace PS4Settings
{
	namespace
	{
		constexpr const char* GlobalFile = "/data/PS4SX2/settings.ini";

		enum class Kind
		{
			Int,
			Bool,
			Float,
			String,
		};

		struct Choice
		{
			int value;
			const char* text; // stored text, String options only
			const char* label;
		};

		struct Option
		{
			const char* group; // header drawn before this option, or nullptr
			const char* label;
			const char* description;
			const char* section;
			const char* key;
			Kind kind;
			std::vector<Choice> choices;
			bool global_only;
		};

		const std::vector<Option>& Options()
		{
			static const std::vector<Option> options = {
				{"CPU AND SPEED", "EE cycle rate",
					"How much work the emulated PS2 CPU (EE) does per frame. Lower is faster in EE-heavy games "
					"(Enter the Matrix, Prince of Persia), but some games run slow or break.",
					"EmuCore/Speedhacks", "EECycleRate", Kind::Int,
					{{-3, nullptr, "50%"}, {-2, nullptr, "60%"}, {-1, nullptr, "75%"}, {0, nullptr, "100% (accurate)"},
						{1, nullptr, "130%"}, {2, nullptr, "180%"}, {3, nullptr, "300%"}},
					false},
				{nullptr, "EE cycle skip",
					"Skips EE cycles in bursts. Stronger than the cycle rate; more games misbehave.",
					"EmuCore/Speedhacks", "EECycleSkip", Kind::Int,
					{{0, nullptr, "Off"}, {1, nullptr, "Mild"}, {2, nullptr, "Moderate"}, {3, nullptr, "Maximum"}}, false},
				{nullptr, "Fast CDVD",
					"Reads the disc or ISO faster than a real PS2 drive: shorter loading, but some games hang.",
					"EmuCore/Speedhacks", "fastCDVD", Kind::Bool, {{0, nullptr, "Off"}, {1, nullptr, "On"}}, false},
				{"GRAPHICS", "Internal resolution",
					"Render resolution. 2x is about 720p; 3x is experimental (meant for PS4 Pro). Higher costs GPU time.",
					"EmuCore/GS", "upscale_multiplier", Kind::Float,
					{{1, nullptr, "1x native (480p)"}, {2, nullptr, "2x (~720p)"}, {3, nullptr, "3x (~1080p)"}}, false},
				{nullptr, "Aspect ratio", "Shape of the picture on the TV. Auto follows the game and its widescreen patch.",
					"EmuCore/GS", "AspectRatio", Kind::String,
					{{0, "Stretch", "Stretch"}, {1, "Auto 4:3/3:2", "Auto"}, {2, "4:3", "4:3"}, {3, "16:9", "16:9"},
						{4, "10:7", "10:7"}},
					false},
				{nullptr, "Widescreen patches",
					"Use PCSX2's widescreen patch for the game when one exists. Set the aspect ratio to Auto or 16:9.",
					"EmuCore",
					"EnableWideScreenPatches", Kind::Bool, {{0, nullptr, "Off"}, {1, nullptr, "On"}}, false},
				{nullptr, "No-interlacing patches",
					"Use PCSX2's no-interlacing patch when one exists: sharper picture, less flicker.", "EmuCore",
					"EnableNoInterlacingPatches", Kind::Bool, {{0, nullptr, "Off"}, {1, nullptr, "On"}}, false},
				{nullptr, "Blending accuracy",
					"Lower costs less GS-thread time (helps GS-bound games such as Spider-Man 2); higher fixes some "
					"effects.",
					"EmuCore/GS", "accurate_blending_unit", Kind::Int,
					{{0, nullptr, "Minimum"}, {1, nullptr, "Basic"}, {2, nullptr, "Medium"}, {3, nullptr, "High"},
						{4, nullptr, "Full"}, {5, nullptr, "Maximum"}},
					false},
				{nullptr, "Texture preloading",
					"How much of a texture is uploaded at once. Full is usually fastest; Partial and None use less "
					"GPU memory.",
					"EmuCore/GS", "texture_preloading", Kind::Int,
					{{0, nullptr, "None"}, {1, nullptr, "Partial"}, {2, nullptr, "Full"}}, false},
				{nullptr, "Texture filtering", "Smoothing of textures. Bilinear (PS2) behaves like the console.",
					"EmuCore/GS", "filter", Kind::Int,
					{{0, nullptr, "Nearest"}, {1, nullptr, "Bilinear (forced)"}, {2, nullptr, "Bilinear (PS2)"},
						{3, nullptr, "Bilinear (forced, not sprites)"}},
					false},
				{nullptr, "Hardware mipmapping", "Emulates PS2 mipmaps on the GPU. Off can be faster in some games.",
					"EmuCore/GS", "hw_mipmap", Kind::Bool, {{0, nullptr, "Off"}, {1, nullptr, "On"}}, false},
				{nullptr, "GS readbacks",
					"How GS memory is read back for the game. 'No readbacks' or 'Unsynchronized' help games that read "
					"back a lot, but can break effects.",
					"EmuCore/GS", "HWDownloadMode", Kind::Int,
					{{0, nullptr, "Accurate"}, {1, nullptr, "Accurate (full)"}, {2, nullptr, "No readbacks"},
						{3, nullptr, "Unsynchronized"}, {4, nullptr, "Disabled"}},
					false},
				{"SYSTEM", "Fast boot", "Skips the PS2 BIOS start-up animation. Applies when the next game starts.",
					"EmuCore", "EnableFastBoot", Kind::Bool, {{0, nullptr, "Off"}, {1, nullptr, "On"}}, true},
				{"LIBRARY", "Cover style",
					"Covers in the game library: flat front covers, or 3D box covers where xlenore/ps2-covers has one "
					"(flat otherwise). Missing covers are downloaded when the library is shown.",
					"PS4SX2", "CoverStyle", Kind::Int, {{0, nullptr, "Flat"}, {1, nullptr, "3D"}}, true},
				{"EXPERIMENTAL", "SMC page protection",
					"Upstream PR #19, on by default: EE code on pages the game never writes to skips the per-block "
					"checks (GoW II +8-15 pp). Applies when the next game starts. Turn off if a game crashes.",
					"PS4SX2", "PageSMC", Kind::Bool, {{0, nullptr, "Off"}, {1, nullptr, "On"}}, true},
				{nullptr, "GS tuning",
					"Upstream PR #7: keeps PS4SX2's GS speed settings (frame preloading, partial invalidation) that "
					"PCSX2 otherwise resets; GameDB fixes stay on. Applies when the next game starts.",
					"PS4SX2", "GSTuning", Kind::Bool, {{0, nullptr, "Off"}, {1, nullptr, "On"}}, true},
				{nullptr, "Fast EE constant loads",
					"From PS5SX2 (build 187), on by default: EE loads and stores at fixed addresses skip a push/pop "
					"of a scratch register. Applies when the next game starts. Turn off if a game crashes.",
					"PS4SX2", "RecConstFast", Kind::Bool, {{0, nullptr, "Off"}, {1, nullptr, "On"}}, true},
			};
			return options;
		}

		// -1: not set in this file; -2: set, but to a value that is not in the list.
		int FindValue(const Option& option, int value)
		{
			for (size_t i = 0; i < option.choices.size(); i++)
			{
				if (option.choices[i].value == value)
					return static_cast<int>(i);
			}
			return -2;
		}

		int ReadIndex(const Option& option, const SettingsInterface& si)
		{
			switch (option.kind)
			{
				case Kind::Int:
				{
					int value;
					return si.GetIntValue(option.section, option.key, &value) ? FindValue(option, value) : -1;
				}
				case Kind::Bool:
				{
					bool value;
					return si.GetBoolValue(option.section, option.key, &value) ? FindValue(option, value ? 1 : 0) : -1;
				}
				case Kind::Float:
				{
					float value;
					if (!si.GetFloatValue(option.section, option.key, &value))
						return -1;
					const long rounded = std::lround(value);
					return std::fabs(value - static_cast<float>(rounded)) < 0.01f ? FindValue(option, static_cast<int>(rounded)) : -2;
				}
				case Kind::String:
				{
					std::string value;
					if (!si.GetStringValue(option.section, option.key, &value))
						return -1;
					for (size_t i = 0; i < option.choices.size(); i++)
					{
						if (value == option.choices[i].text)
							return static_cast<int>(i);
					}
					return -2;
				}
			}
			return -1;
		}

		void WriteIndex(SettingsInterface& si, const Option& option, int index)
		{
			const Choice& choice = option.choices[static_cast<size_t>(index)];
			switch (option.kind)
			{
				case Kind::Int:
					si.SetIntValue(option.section, option.key, choice.value);
					break;
				case Kind::Bool:
					si.SetBoolValue(option.section, option.key, choice.value != 0);
					break;
				case Kind::Float:
					si.SetFloatValue(option.section, option.key, static_cast<float>(choice.value));
					break;
				case Kind::String:
					si.SetStringValue(option.section, option.key, choice.text);
					break;
			}
		}

		const char* IndexLabel(const Option& option, int index)
		{
			if (index >= 0)
				return option.choices[static_cast<size_t>(index)].label;
			return index == -2 ? "Custom" : "-";
		}

		INISettingsInterface& GlobalIni()
		{
			static INISettingsInterface ini(GlobalFile);
			static const bool loaded = ini.Load();
			(void)loaded;
			return ini;
		}

		// The port's own value of each option (defaults + marker files), before settings.ini.
		std::vector<int> s_defaults;

		int BaseIndex(const Option& option)
		{
			auto lock = Host::GetSettingsLock();
			SettingsInterface* base = Host::Internal::GetBaseSettingsLayer();
			return base ? ReadIndex(option, *base) : -1;
		}

		void WriteBase(const Option& option, int index)
		{
			auto lock = Host::GetSettingsLock();
			if (SettingsInterface* base = Host::Internal::GetBaseSettingsLayer())
				WriteIndex(*base, option, index);
		}

		enum class Scope
		{
			None,
			Global,
			Game,
		};

		struct Row
		{
			bool header = false;
			bool action = false;
			bool overridden = false; // set in settings.ini (global) or in the game file (game)
			int option = -1;
			std::string label;
			std::string value;
			std::string description;
		};

		struct Snapshot
		{
			bool visible = false;
			std::string title;
			std::string subtitle;
			std::string status;
			std::string hint;
			std::vector<Row> rows;
			size_t selected = 0;
		};

		// CPU thread.
		Scope s_scope = Scope::None;
		std::unique_ptr<INISettingsInterface> s_game_ini;
		std::string s_game_title;
		std::string s_game_id;
		std::string s_status;
		std::vector<Row> s_rows;
		size_t s_selected = 0;

		// Copied for the GS thread.
		std::mutex s_snapshot_lock;
		Snapshot s_snapshot;

		bool OptionVisible(const Option& option)
		{
			return s_scope == Scope::Global || !option.global_only;
		}

		void BuildRows()
		{
			s_rows.clear();
			const auto& options = Options();
			for (size_t i = 0; i < options.size(); i++)
			{
				const Option& option = options[i];
				if (!OptionVisible(option))
					continue;
				if (option.group)
				{
					Row header;
					header.header = true;
					header.label = option.group;
					s_rows.push_back(std::move(header));
				}

				Row row;
				row.option = static_cast<int>(i);
				row.label = option.label;
				row.description = option.description;
				const int base_index = BaseIndex(option);
				if (s_scope == Scope::Global)
				{
					row.overridden = ReadIndex(option, GlobalIni()) != -1;
					row.value = IndexLabel(option, base_index);
				}
				else
				{
					const int game_index = s_game_ini ? ReadIndex(option, *s_game_ini) : -1;
					row.overridden = game_index != -1;
					row.value = row.overridden ? std::string(IndexLabel(option, game_index)) :
					                             std::string("Global: ") + IndexLabel(option, base_index);
				}
				s_rows.push_back(std::move(row));
			}

			Row reset;
			reset.action = true;
			reset.label = s_scope == Scope::Global ? "Reset all to PS4SX2 defaults" : "Clear all settings for this game";
			reset.description = s_scope == Scope::Global ?
			                        "Removes every value from /data/PS4SX2/settings.ini." :
			                        "Removes these options from the game's settings file; the global values apply again.";
			s_rows.push_back(std::move(reset));

			s_selected = std::min(s_selected, s_rows.size() - 1);
			while (s_rows[s_selected].header && s_selected + 1 < s_rows.size())
				s_selected++;
		}

		void Publish()
		{
			{
				std::lock_guard<std::mutex> lock(s_snapshot_lock);
				s_snapshot.visible = (s_scope != Scope::None);
				if (s_snapshot.visible)
				{
					s_snapshot.title = s_scope == Scope::Global ? "Settings" : "Game settings";
					s_snapshot.subtitle = s_scope == Scope::Global ?
					                          "For every game. Stored in /data/PS4SX2/settings.ini; applies when a game starts." :
					                          (s_game_title + "   " + s_game_id);
					s_snapshot.status = s_status;
					s_snapshot.hint = s_scope == Scope::Global ?
					                      "Up/Down: select   Left/Right: change   X: back to default   Circle: back   L1/R1: other page" :
					                      "Up/Down: select   Left/Right: change   X: use global value   Circle: back";
					s_snapshot.rows = s_rows;
					s_snapshot.selected = s_selected;
				}
				else
				{
					s_snapshot.rows.clear();
				}
			}
			// Paused emulation produces no frames: draw the change now. The library menu redraws by itself.
			if (VMManager::HasValidVM())
			{
				MTGS::RunOnGSThread([]() { GSPresentCurrentFrame(); });
				MTGS::WaitGS(false);
			}
		}

		void ApplyGame(const char* what)
		{
			Error error;
			s_game_ini->RemoveEmptySections();
			if (s_game_ini->IsEmpty())
			{
				// Nothing left for this game: remove the file, so the game uses the global values again.
				if (FileSystem::FileExists(s_game_ini->GetFileName().c_str()) &&
					!FileSystem::DeleteFilePath(s_game_ini->GetFileName().c_str(), &error))
				{
					s_status = "Could not remove " + s_game_ini->GetFileName();
					ProbeLog("Game settings: remove failed %s\n", s_game_ini->GetFileName().c_str());
					return;
				}
			}
			else if (!s_game_ini->Save(&error))
			{
				s_status = "Could not save " + s_game_ini->GetFileName();
				ProbeLog("Game settings: save FAILED %s: %s\n", s_game_ini->GetFileName().c_str(),
					error.GetDescription().c_str());
				return;
			}
			const bool reloaded = VMManager::ReloadGameSettings();
			ProbeLog("Game settings: applied (layer %s)\n", reloaded ? "reloaded" : "unchanged");
			s_status = std::string(what) + " - saved for this game and applied.";
		}

		void SaveGlobal(const char* what)
		{
			Error error;
			if (GlobalIni().Save(&error))
			{
				s_status = std::string(what) + " - saved; applies when a game starts.";
				ProbeLog("Settings: saved %s\n", GlobalFile);
			}
			else
			{
				s_status = std::string("Could not save ") + GlobalFile;
				ProbeLog("Settings: save FAILED %s: %s\n", GlobalFile, error.GetDescription().c_str());
			}
		}

		void ChangeOption(size_t option_index, int delta)
		{
			const Option& option = Options()[option_index];
			const int count = static_cast<int>(option.choices.size());
			if (s_scope == Scope::Global)
			{
				int index = BaseIndex(option);
				index = std::clamp(index < 0 ? 0 : index + delta, 0, count - 1);
				WriteIndex(GlobalIni(), option, index);
				WriteBase(option, index);
				ProbeLog("Settings: %s = %s (settings.ini)\n", option.label, option.choices[index].label);
				SaveGlobal(option.label);
			}
			else
			{
				int index = ReadIndex(option, *s_game_ini);
				if (index < 0)
				{
					// Start from the value the game uses now.
					const int base = BaseIndex(option);
					index = base < 0 ? 0 : base;
				}
				index = std::clamp(index + delta, 0, count - 1);
				WriteIndex(*s_game_ini, option, index);
				ProbeLog("Game settings: %s = %s (%s)\n", option.label, option.choices[index].label,
					s_game_ini->GetFileName().c_str());
				ApplyGame(option.label);
			}
		}

		void ResetOption(size_t option_index)
		{
			const Option& option = Options()[option_index];
			SettingsInterface& file = s_scope == Scope::Global ? static_cast<SettingsInterface&>(GlobalIni()) : *s_game_ini;
			if (!file.ContainsValue(option.section, option.key))
			{
				s_status = s_scope == Scope::Global ? std::string(option.label) + " already uses the PS4SX2 default." :
				                                      std::string(option.label) + " already uses the global value.";
				return;
			}
			if (s_scope == Scope::Global)
			{
				GlobalIni().DeleteValue(option.section, option.key);
				if (option_index < s_defaults.size() && s_defaults[option_index] >= 0)
					WriteBase(option, s_defaults[option_index]);
				ProbeLog("Settings: %s back to the PS4SX2 default\n", option.label);
				SaveGlobal(option.label);
			}
			else
			{
				s_game_ini->DeleteValue(option.section, option.key);
				ProbeLog("Game settings: %s uses the global value\n", option.label);
				ApplyGame(option.label);
			}
		}

		void ResetAll()
		{
			const auto& options = Options();
			for (size_t i = 0; i < options.size(); i++)
			{
				if (!OptionVisible(options[i]))
					continue;
				if (s_scope == Scope::Global)
				{
					GlobalIni().DeleteValue(options[i].section, options[i].key);
					if (i < s_defaults.size() && s_defaults[i] >= 0)
						WriteBase(options[i], s_defaults[i]);
				}
				else
				{
					s_game_ini->DeleteValue(options[i].section, options[i].key);
				}
			}
			if (s_scope == Scope::Global)
			{
				ProbeLog("Settings: all values reset\n");
				SaveGlobal("All settings reset");
			}
			else
			{
				ProbeLog("Game settings: all options use the global values\n");
				ApplyGame("All game settings cleared");
			}
		}
	} // namespace

	void ApplyGlobal(SettingsInterface& base)
	{
		const auto& options = Options();
		s_defaults.assign(options.size(), -1);
		unsigned applied = 0;
		for (size_t i = 0; i < options.size(); i++)
		{
			s_defaults[i] = ReadIndex(options[i], base);
			const int index = ReadIndex(options[i], GlobalIni());
			if (index >= 0)
			{
				WriteIndex(base, options[i], index);
				applied++;
				ProbeLog("Settings: %s = %s (from settings.ini)\n", options[i].label, options[i].choices[index].label);
			}
			else if (index == -2)
			{
				ProbeLog("Settings: %s has a value in settings.ini that is not in the list; ignored\n", options[i].label);
			}
		}
		ProbeLog("Settings: %u value(s) applied from %s (%s)\n", applied, GlobalFile,
			FileSystem::FileExists(GlobalFile) ? "file found" : "no file yet");
	}

	bool IsOpen()
	{
		return s_scope != Scope::None;
	}

	void OpenGlobal()
	{
		s_scope = Scope::Global;
		s_game_ini.reset();
		s_status.clear();
		s_selected = 0;
		BuildRows();
		ProbeLog("Settings: global page opened\n");
		Publish();
	}

	bool OpenGame()
	{
		const std::string serial = VMManager::GetDiscSerial();
		const u32 crc = VMManager::GetDiscCRC();
		if (crc == 0)
		{
			ProbeLog("Game settings: no game CRC yet, page not opened\n");
			return false;
		}
		std::string path = VMManager::GetGameSettingsPath(serial, crc);
		if (!FileSystem::FileExists(path.c_str()))
		{
			// VMManager also reads the older <CRC>.ini name; edit that file when it is the one in use.
			std::string legacy = VMManager::GetGameSettingsPath({}, crc);
			if (FileSystem::FileExists(legacy.c_str()))
				path = std::move(legacy);
		}
		s_game_ini = std::make_unique<INISettingsInterface>(path);
		s_game_ini->Load();
		s_game_title = VMManager::GetTitle(true);
		char id[64];
		std::snprintf(id, sizeof(id), "%s  (CRC %08X)", serial.empty() ? "no serial" : serial.c_str(), crc);
		s_game_id = id;
		s_scope = Scope::Game;
		s_status.clear();
		s_selected = 0;
		BuildRows();
		ProbeLog("Game settings: page opened for %s, file %s\n", s_game_id.c_str(), path.c_str());
		Publish();
		return true;
	}

	void Close()
	{
		if (s_scope == Scope::None)
			return;
		s_scope = Scope::None;
		s_game_ini.reset();
		s_rows.clear();
		Publish();
	}

	bool HandleInput(Input input)
	{
		if (s_scope == Scope::None)
			return false;

		const auto selectable = [](size_t index) { return !s_rows[index].header; };
		switch (input)
		{
			case Input::Cancel:
				Close();
				return false;

			case Input::Up:
				for (size_t i = s_selected; i > 0;)
				{
					if (selectable(--i))
					{
						s_selected = i;
						break;
					}
				}
				break;

			case Input::Down:
				for (size_t i = s_selected + 1; i < s_rows.size(); i++)
				{
					if (selectable(i))
					{
						s_selected = i;
						break;
					}
				}
				break;

			case Input::Left:
			case Input::Right:
				if (s_rows[s_selected].option >= 0)
				{
					ChangeOption(static_cast<size_t>(s_rows[s_selected].option), input == Input::Left ? -1 : 1);
					BuildRows();
				}
				break;

			case Input::Confirm:
				if (s_rows[s_selected].action)
					ResetAll();
				else if (s_rows[s_selected].option >= 0)
					ResetOption(static_cast<size_t>(s_rows[s_selected].option));
				BuildRows();
				break;
		}
		Publish();
		return true;
	}

	bool Render()
	{
		std::lock_guard<std::mutex> lock(s_snapshot_lock);
		const Snapshot& snap = s_snapshot;
		if (!snap.visible || snap.rows.empty())
			return false;

		ImDrawList* draw = ImGui::GetForegroundDrawList();
		ImFont* font = ImGui::GetFont();
		const ImVec2 size = ImGui::GetIO().DisplaySize;
		const float scale = std::min(size.x / 1920.0f, size.y / 1080.0f);
		const ImVec2 origin((size.x - 1920.0f * scale) * 0.5f, (size.y - 1080.0f * scale) * 0.5f);
		const auto point = [&](float x, float y) { return ImVec2(origin.x + x * scale, origin.y + y * scale); };

		const ImU32 white = IM_COL32(239, 246, 253, 255);
		const ImU32 muted = IM_COL32(145, 171, 193, 255);
		const ImU32 accent = IM_COL32(45, 153, 255, 255);
		const ImU32 changed = IM_COL32(255, 209, 102, 255);

		draw->AddRectFilled(ImVec2(0, 0), size, IM_COL32(0, 5, 14, 200));
		draw->AddRectFilled(point(64, 38), point(1856, 1042), IM_COL32(7, 24, 40, 240), 24.0f * scale);
		draw->AddRect(point(64, 38), point(1856, 1042), IM_COL32(36, 127, 204, 235), 24.0f * scale, 2.0f * scale);
		draw->AddRectFilled(point(64, 38), point(1856, 160), IM_COL32(4, 19, 34, 220), 24.0f * scale);
		draw->AddLine(point(64, 160), point(1856, 160), IM_COL32(38, 103, 157, 150), 1.0f * scale);
		draw->AddText(font, 34.0f * scale, point(112, 64), white, snap.title.c_str());
		draw->AddText(font, 18.0f * scale, point(114, 112), muted, snap.subtitle.c_str());

		constexpr float list_top = 180.0f;
		constexpr float row_height = 50.0f;
		constexpr size_t visible_rows = 13;
		size_t first = 0;
		if (snap.rows.size() > visible_rows)
		{
			first = snap.selected > visible_rows / 2 ? snap.selected - visible_rows / 2 : 0;
			first = std::min(first, snap.rows.size() - visible_rows);
		}

		for (size_t i = first; i < snap.rows.size() && i < first + visible_rows; i++)
		{
			const Row& row = snap.rows[i];
			const float y = list_top + static_cast<float>(i - first) * row_height;
			if (row.header)
			{
				draw->AddText(font, 18.0f * scale, point(118, y + 18), accent, row.label.c_str());
				continue;
			}
			const bool selected = (i == snap.selected);
			draw->AddRectFilled(point(104, y + 2), point(1816, y + row_height - 4),
				selected ? IM_COL32(20, 77, 125, 255) : IM_COL32(11, 33, 52, 255), 8.0f * scale);
			if (selected)
				draw->AddRect(point(104, y + 2), point(1816, y + row_height - 4), accent, 8.0f * scale, 2.0f * scale);
			draw->AddText(font, 24.0f * scale, point(130, y + 10), row.action ? changed : white, row.label.c_str());
			if (row.action)
				continue;

			const std::string value = selected ? ("<  " + row.value + "  >") : row.value;
			const float width = font->CalcTextSizeA(24.0f * scale, FLT_MAX, 0.0f, value.c_str()).x;
			const ImVec2 value_pos = point(1790, y + 10);
			draw->AddText(font, 24.0f * scale, ImVec2(value_pos.x - width, value_pos.y),
				row.overridden ? changed : (selected ? white : muted), value.c_str());
		}

		if (snap.rows.size() > visible_rows)
		{
			// Scroll position.
			const float track_top = list_top, track_bottom = list_top + visible_rows * row_height;
			const float total = static_cast<float>(snap.rows.size());
			const float a = track_top + (track_bottom - track_top) * static_cast<float>(first) / total;
			const float b = track_top + (track_bottom - track_top) * static_cast<float>(first + visible_rows) / total;
			draw->AddRectFilled(point(1830, a), point(1838, b), IM_COL32(49, 111, 155, 255), 4.0f * scale);
		}

		const Row& current = snap.rows[std::min(snap.selected, snap.rows.size() - 1)];
		draw->AddText(font, 19.0f * scale, point(118, 846), muted, current.description.c_str(), nullptr,
			1680.0f * scale);
		if (!snap.status.empty())
			draw->AddText(font, 19.0f * scale, point(118, 920), changed, snap.status.c_str());
		draw->AddText(font, 19.0f * scale, point(118, 970), muted, snap.hint.c_str());
		draw->AddText(font, 16.0f * scale, point(1360, 974), changed, "Yellow = changed here");
		return true;
	}
} // namespace PS4Settings
