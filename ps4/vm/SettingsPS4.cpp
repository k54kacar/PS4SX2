// SPDX-License-Identifier: GPL-3.0+
// (AI-assisted) PS4SX2 settings pages, see SettingsPS4.h. Needs proper testing on the console.
#include "SettingsPS4.h"
#include "GameMenu.h"
#include "MenuThemes.h"
#include "SaveStateSlotsPS4.h"

#include "GS/GS.h"
#include "Host.h"
#include "INISettingsInterface.h"
#include "MTGS.h"
#include "Patch.h"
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
#include <string_view>
#include <utility>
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
				// (AI-assisted) The main VU1 clamp switch (PCSX2's "Normal" vs "None"); Sony's PS2 Classics configs set
				// VU1 clamping per game too (--vu1-no-clamping). Needs proper testing on the console.
				{nullptr, "VU1 clamping",
					"How the VU1 (3D geometry) keeps floats in range. None skips the checks and is faster in VU1-heavy games "
					"(God of War II); some games then show broken or missing geometry. Applies when the game starts.",
					"EmuCore/CPU/Recompiler", "vu1Overflow", Kind::Bool, {{0, nullptr, "None (faster)"}, {1, nullptr, "Normal"}}, false},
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
				// (AI-assisted) PCSX2's TV shader slots; 1, 2, 3 and 5 are PS5SX2's filters (present.glsl, ORBIS_TVFX).
				{nullptr, "TV filter",
					"A retro look for the picture: Scanlines (a thin dark line between the 480 lines), VHS soft and VHS (a tape; "
					"VHS wobbles like a worn one), CRT (a curved tube with beam lines). From PS5SX2. Costs a little GPU time.",
					"EmuCore/GS", "TVShader", Kind::Int,
					{{0, nullptr, "Off"}, {1, nullptr, "Scanlines"}, {2, nullptr, "VHS soft"}, {3, nullptr, "VHS"}, {5, nullptr, "CRT"}},
					false},
				{nullptr, "Widescreen patches",
					"Use PCSX2's widescreen patch for every game that has one. Set the aspect ratio to Auto or 16:9. "
					"Per game: Game settings > PATCHES.",
					"EmuCore",
					"EnableWideScreenPatches", Kind::Bool, {{0, nullptr, "Off"}, {1, nullptr, "On"}}, true},
				{nullptr, "No-interlacing patches",
					"Use PCSX2's no-interlacing patch for every game that has one: sharper picture, less flicker. "
					"Per game: Game settings > PATCHES.",
					"EmuCore",
					"EnableNoInterlacingPatches", Kind::Bool, {{0, nullptr, "Off"}, {1, nullptr, "On"}}, true},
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
				// (AI-assisted) MenuThemes.cpp; Classic is the menu as it was before.
				{"LIBRARY", "Theme", "How the menu looks, in the library and during a game. Changes at once.",
					"PS4SX2", "Theme", Kind::String,
					{{0, "stage", "Stage"}, {1, "index", "Index"}, {2, "crossbar", "Crossbar"}, {3, "classic", "Classic"}}, true},
				{nullptr, "Cover style",
					"Covers in the game library: flat front covers, or 3D box covers where xlenore/ps2-covers has one "
					"(flat otherwise). Missing covers are downloaded when the library is shown.",
					"PS4SX2", "CoverStyle", Kind::Int, {{0, nullptr, "Flat"}, {1, nullptr, "3D"}}, true},
				{nullptr, "Start-up film",
					"The PlayStation 2 film when the app starts, and again when you come back from a game. Off saves about "
					"3 seconds each time.",
					"PS4SX2", "StartupFilm", Kind::Bool, {{0, nullptr, "Off"}, {1, nullptr, "On"}}, true},
				{nullptr, "Loading bar",
					"The bar from 0 to 100%. Off skips it when the app starts, which saves about 2 seconds, and leaves the bar "
					"out while a game loads.",
					"PS4SX2", "LoadingBar", Kind::Bool, {{0, nullptr, "Off"}, {1, nullptr, "On"}}, true},
				{"EXPERIMENTAL", "SMC page protection",
					"Upstream PR #19, on by default: EE code on pages the game never writes to skips the per-block "
					"checks (GoW II +8-15 pp). Applies when the next game starts. Turn off if a game crashes.",
					"PS4SX2", "PageSMC", Kind::Bool, {{0, nullptr, "Off"}, {1, nullptr, "On"}}, false},
				{nullptr, "GS tuning",
					"Upstream PR #7: keeps PS4SX2's GS speed settings (frame preloading, partial invalidation) that "
					"PCSX2 otherwise resets; GameDB fixes stay on. Applies when the next game starts.",
					"PS4SX2", "GSTuning", Kind::Bool, {{0, nullptr, "Off"}, {1, nullptr, "On"}}, false},
				{nullptr, "Fast EE constant loads",
					"From PS5SX2 (build 187), on by default: EE loads and stores at fixed addresses skip a push/pop "
					"of a scratch register. Applies when the next game starts. Turn off if a game crashes.",
					"PS4SX2", "RecConstFast", Kind::Bool, {{0, nullptr, "Off"}, {1, nullptr, "On"}}, false},
				{nullptr, "Fast audio",
					"On by default: mixes the PS2's 48 voices in blocks and stretches the sound on its own thread, so the EE has more "
					"time for the game. Turn off if a game has missing or crackling sound. Applies when the next game starts.",
					"PS4SX2", "FastAudio", Kind::Bool, {{0, nullptr, "Off"}, {1, nullptr, "On"}}, false},
				{nullptr, "Sound on its own core",
					"On by default: another CPU core mixes the PS2's sound while the EE goes on with the game. Needs Fast audio. Turn off "
					"if a game has missing or crackling sound. Applies when the next game starts.",
					"PS4SX2", "SoundThread", Kind::Bool, {{0, nullptr, "Off"}, {1, nullptr, "On"}}, false},
				{nullptr, "Fast GS memory clears",
					"From PS5SX2, on by default: GS memory clears outside the page-aligned fast path fill whole 256-byte blocks "
					"instead of pixel by pixel (Guitar Hero III: 6-7x less clearing time). Applies when the next game starts.",
					"PS4SX2", "GSClearBlocks", Kind::Bool, {{0, nullptr, "Off"}, {1, nullptr, "On"}}, false},
				{nullptr, "VIF dynarec",
					"On by default since PKG-52 (God of War II gameplay +6%): compiles the VIF unpacks (geometry sent to the VUs) to native code, as PCSX2 on a PC does, "
					"instead of a loop of small unpackers. Can help VU1-heavy games (God of War II). Applies when the next game "
					"starts. Turn off if a game shows broken geometry or crashes.",
					"PS4SX2", "VifDynarec", Kind::Bool, {{0, nullptr, "Off"}, {1, nullptr, "On"}}, false},
			};
			return options;
		}

		// (AI-assisted) The themes explain each option in a sentence or two; Classic keeps the longer texts above.
		std::string PlainDescription(const Option& option)
		{
			struct Text
			{
				const char* key;
				const char* text;
			};
			static constexpr Text texts[] = {
				{"EECycleRate", "How much work the emulated PS2 processor does per frame. Lower makes heavy games faster, but some games then run slow or break."},
				{"EECycleSkip", "Stronger than the cycle rate, and more games misbehave with it."},
				{"vu1Overflow", "None is faster in games with a lot of 3D geometry, such as God of War II. Some games then show broken shapes. Applies when a game starts."},
				{"fastCDVD", "Shorter loading than a real PS2 drive. Some games hang with it."},
				{"upscale_multiplier", "Sharper 3D for more work on the graphics chip. 3x is experimental and meant for the PS4 Pro."},
				{"AspectRatio", "The shape of the picture on your TV. Auto follows the game and its widescreen patch."},
				{"TVShader", "Makes the picture look like an old TV or a video tape."},
				{"EnableWideScreenPatches", "Uses the widescreen patch for every game that has one. Set the aspect ratio to Auto or 16:9."},
				{"EnableNoInterlacingPatches", "A sharper picture with less flicker, for every game that has the patch."},
				{"accurate_blending_unit", "Higher fixes some see-through effects. Lower is faster in games such as Spider-Man 2."},
				{"texture_preloading", "Full is usually fastest. The others use less graphics memory."},
				{"filter", "How textures are smoothed. Bilinear (PS2) looks like the console."},
				{"hw_mipmap", "Off can be faster in some games."},
				{"HWDownloadMode", "The last three help a few games that read the picture back often, but can break effects."},
				{"EnableFastBoot", "Skips the PS2 start-up animation when a game starts."},
				{"CoverStyle", "Flat front covers, or 3D boxes where they exist. Missing covers are downloaded."},
				{"StartupFilm", "The PlayStation 2 film when the app starts and after every game. Off saves about 3 seconds each time."},
				{"LoadingBar", "The bar from 0 to 100%. Off saves about 2 seconds when the app starts, and leaves the bar out while a game loads."},
				{"PageSMC", "A speed-up. Turn it off if a game crashes. Applies when the next game starts."},
				{"GSTuning", "Keeps this app's faster graphics settings. Applies when the next game starts."},
				{"RecConstFast", "A speed-up. Turn it off if a game crashes. Applies when the next game starts."},
				{"FastAudio", "Leaves more time for the game. Turn it off if sound crackles or goes missing. Applies when the next game starts."},
				{"SoundThread", "Another CPU core makes the sound. Needs Fast audio. Turn it off if sound crackles. Applies when the next game starts."},
				{"GSClearBlocks", "A speed-up for games such as Guitar Hero III. Applies when the next game starts."},
				{"VifDynarec", "Helps games with a lot of 3D geometry. Turn it off if a game shows broken shapes. Applies when the next game starts."},
			};
			for (const Text& text : texts)
			{
				if (std::string_view(text.key) == option.key)
					return text.text;
			}
			return option.description;
		}
		std::string PlainGroup(const std::string& group)
		{
			return group == "CPU AND SPEED" ? "Speed" :
			       group == "GRAPHICS"      ? "Picture" :
			       group == "SYSTEM"        ? "System" :
			       group == "LIBRARY"       ? "Menu" :
			       group == "EXPERIMENTAL"  ? "Experimental" :
			       group == "PATCHES"       ? "Patches" :
			       group == "SAVE STATES"   ? "Save states" :
			                                  group;
		}
		std::string PlainLabel(std::string label) // "2x (~720p)" -> "2x (about 720p)"
		{
			if (const size_t at = label.find('~'); at != std::string::npos)
				label.replace(at, 1, "about ");
			return label;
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
			int patch = -1; // (AI-assisted) index into s_patches (Game settings > PATCHES)
			unsigned state_slot = 0; // (AI-assisted) 1..5: a save state slot (Game settings > SAVE STATES)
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
			bool running = false; // the game of the page
		};

		// CPU thread.
		Scope s_scope = Scope::None;
		std::unique_ptr<INISettingsInterface> s_game_ini;
		std::string s_game_title;
		std::string s_game_id;
		// (AI-assisted) The game the page is for; false running = opened from the library (Game settings
		// page) for a game that is not started: values are saved and apply when the game starts.
		PS4SaveStates::Game s_game;
		bool s_game_running = false;
		unsigned s_start_slot = 0; // TakeStartSlot
		std::string s_status;
		std::vector<Row> s_rows;
		size_t s_selected = 0;

		// (AI-assisted) Game settings: the game's patches from PCSX2's patch database (patches.tar), as in
		// PCSX2's Patches page. Enabled ones are listed in the game file, [Patches] Enable = <name>; the
		// widescreen and no-interlacing patches follow the global switches unless [Patches] Disable lists them.
		struct PatchEntry
		{
			std::string name;
			std::string description;
			bool globally_toggleable = false;
		};
		std::vector<PatchEntry> s_patches;
		unsigned s_pending_delete_slot = 0; // Square twice on a save state row deletes it
		bool s_pending_action = false; // (AI-assisted) themes: Cross twice on "Reset all"

		// Copied for the GS thread.
		std::mutex s_snapshot_lock;
		Snapshot s_snapshot;
		std::shared_ptr<const PS4Theme::Settings> s_theme_view;

		void ApplyGame(const char* what);

		bool ListContains(const std::vector<std::string>& list, const std::string& name)
		{
			return std::find(list.begin(), list.end(), name) != list.end();
		}

		// The global switch a widescreen/no-interlacing patch follows (as the running game uses it; from the
		// library: the global value it will start with).
		bool PatchGlobalSwitch(const PatchEntry& patch)
		{
			if (!patch.globally_toggleable)
				return false;
			const bool widescreen = patch.name == "Widescreen 16:9";
			if (s_game_running)
				return widescreen ? EmuConfig.EnableWideScreenPatches : EmuConfig.EnableNoInterlacingPatches;
			return Host::GetBaseBoolSettingValue("EmuCore", widescreen ? "EnableWideScreenPatches" : "EnableNoInterlacingPatches", false);
		}

		bool PatchEnabled(const PatchEntry& patch, bool* overridden = nullptr)
		{
			const auto enabled = s_game_ini->GetStringList(Patch::PATCHES_CONFIG_SECTION, Patch::PATCH_ENABLE_CONFIG_KEY);
			const auto disabled = s_game_ini->GetStringList(Patch::PATCHES_CONFIG_SECTION, Patch::PATCH_DISABLE_CONFIG_KEY);
			const bool in_enabled = ListContains(enabled, patch.name);
			const bool in_disabled = ListContains(disabled, patch.name);
			if (overridden)
				*overridden = in_enabled || in_disabled;
			return in_enabled || (PatchGlobalSwitch(patch) && !in_disabled);
		}

		void TogglePatch(const PatchEntry& patch)
		{
			const char* section = Patch::PATCHES_CONFIG_SECTION;
			const bool on = PatchEnabled(patch);
			const bool global_on = PatchGlobalSwitch(patch);
			s_game_ini->RemoveFromStringList(section, Patch::PATCH_ENABLE_CONFIG_KEY, patch.name.c_str());
			s_game_ini->RemoveFromStringList(section, Patch::PATCH_DISABLE_CONFIG_KEY, patch.name.c_str());
			if (on && global_on)
				s_game_ini->AddToStringList(section, Patch::PATCH_DISABLE_CONFIG_KEY, patch.name.c_str());
			else if (!on && !global_on)
				s_game_ini->AddToStringList(section, Patch::PATCH_ENABLE_CONFIG_KEY, patch.name.c_str());
			ProbeLog("Game settings: patch '%s' %s\n", patch.name.c_str(), on ? "off" : "on");
			ApplyGame(patch.name.c_str());
			if (s_status.rfind("Could not", 0) != 0)
				s_status = patch.name + (on ? " off" : " on") + " for this game." +
				           (s_game_running ? " Patches that apply at boot need a game restart." : " Applies when the game starts.");
		}

		void ResetPatch(const PatchEntry& patch)
		{
			s_game_ini->RemoveFromStringList(Patch::PATCHES_CONFIG_SECTION, Patch::PATCH_ENABLE_CONFIG_KEY, patch.name.c_str());
			s_game_ini->RemoveFromStringList(Patch::PATCHES_CONFIG_SECTION, Patch::PATCH_DISABLE_CONFIG_KEY, patch.name.c_str());
			ProbeLog("Game settings: patch '%s' back to its default\n", patch.name.c_str());
			ApplyGame(patch.name.c_str());
		}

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

			if (s_scope == Scope::Game)
			{
				Row patches_header;
				patches_header.header = true;
				patches_header.label = "PATCHES";
				s_rows.push_back(std::move(patches_header));
				if (s_patches.empty())
				{
					Row none;
					none.header = true;
					none.label = "No patches for this game in PCSX2's database.";
					s_rows.push_back(std::move(none));
				}
				for (size_t i = 0; i < s_patches.size(); i++)
				{
					Row row;
					row.patch = static_cast<int>(i);
					row.label = s_patches[i].name;
					row.description = s_patches[i].description.empty() ? "A patch from PCSX2's database." : s_patches[i].description;
					if (s_patches[i].globally_toggleable)
						row.description += "  (Follows the global switch in Settings unless set here.)";
					bool overridden = false;
					row.value = PatchEnabled(s_patches[i], &overridden) ? "On" : "Off";
					row.overridden = overridden;
					s_rows.push_back(std::move(row));
				}
				Row states_header;
				states_header.header = true;
				states_header.label = "SAVE STATES";
				s_rows.push_back(std::move(states_header));
				for (unsigned slot = 1; slot <= PS4SaveStates::SlotCount; slot++)
				{
					Row row;
					row.state_slot = slot;
					row.label = "Save state slot " + std::to_string(slot);
					row.value = PS4SaveStates::SlotAge(s_game, slot);
					row.description = s_game_running ?
					                      "Press Square twice to delete this slot (and its backup). Saving and loading: emulator menu (L1+R1+L3+R3)." :
					                      "X starts the game from this save state. Press Square twice to delete it (and its backup).";
					s_rows.push_back(std::move(row));
				}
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

		// (AI-assisted) The same rows for the menu themes.
		std::shared_ptr<const PS4Theme::Settings> BuildThemeView()
		{
			using Kind = PS4Theme::SettingRow::Kind;
			if (s_scope == Scope::None)
				return nullptr;
			auto view = std::make_shared<PS4Theme::Settings>();
			view->game = s_scope == Scope::Game;
			view->running = s_game_running;
			view->game_title = s_game_title;
			view->status = s_status;
			view->selected = s_selected;
			view->rows.reserve(s_rows.size());
			for (const Row& row : s_rows)
			{
				PS4Theme::SettingRow out;
				out.label = row.label;
				out.value = row.value;
				out.description = row.description;
				out.changed = row.overridden;
				if (row.header)
				{
					out.kind = Kind::Header;
					out.label = PlainGroup(row.label);
				}
				else if (row.action)
				{
					out.kind = Kind::Action;
					out.label = view->game ? "Clear all settings for this game" : "Reset all settings";
					out.description = view->game ? "The settings for all games apply again. Press Cross twice." :
					                               "Every setting goes back to how PS4SX2 came. Press Cross twice.";
				}
				else if (row.patch >= 0)
				{
					out.kind = Kind::Patch;
					out.choices = {"Off", "On"};
					out.choice = row.value == "On" ? 1 : 0;
					out.default_choice = PatchGlobalSwitch(s_patches[static_cast<size_t>(row.patch)]) ? 1 : 0;
				}
				else if (row.state_slot != 0)
				{
					out.kind = Kind::SaveState;
					out.label = "Slot " + std::to_string(row.state_slot);
					out.description = s_game_running ? "Press Square twice to delete this slot and its backup." :
					                                   "Cross starts the game from this save state. Press Square twice to delete it and its backup.";
				}
				else
				{
					const Option& option = Options()[static_cast<size_t>(row.option)];
					const int base = BaseIndex(option);
					const int own = view->game && s_game_ini ? ReadIndex(option, *s_game_ini) : -1;
					const int index = own != -1 ? own : base;
					out.description = PlainDescription(option);
					for (const Choice& choice : option.choices)
						out.choices.push_back(PlainLabel(choice.label));
					out.choice = std::max(index, -1);
					out.value = PlainLabel(IndexLabel(option, index));
					// One game follows the setting for all games; those follow the port's own defaults.
					out.default_choice = view->game ? std::max(base, -1) :
					                     static_cast<size_t>(row.option) < s_defaults.size() ? std::max(s_defaults[static_cast<size_t>(row.option)], -1) :
					                                                                           -1;
					if (!view->game)
						out.changed = out.choice != out.default_choice;
				}
				view->rows.push_back(std::move(out));
			}
			return view;
		}

		void Publish()
		{
			auto theme_view = BuildThemeView();
			{
				std::lock_guard<std::mutex> lock(s_snapshot_lock);
				s_theme_view = std::move(theme_view);
				s_snapshot.visible = (s_scope != Scope::None);
				if (s_snapshot.visible)
				{
					s_snapshot.title = s_scope == Scope::Global ? "Settings" : "Game settings";
					s_snapshot.subtitle = s_scope == Scope::Global ?
					                          "For every game. Stored in /data/PS4SX2/settings.ini; applies when a game starts." :
					                          (s_game_title + "   " + s_game_id +
					                              (s_game_running ? std::string() : std::string("   (not running: applies when it starts)")));
					s_snapshot.status = s_status;
					s_snapshot.hint = s_scope == Scope::Global ?
					                      "Up/Down: select   Left/Right: change   X: back to default   Circle: back   L1/R1: other page" :
					                  s_game_running ? "Up/Down: select   Left/Right: change   X: use global value   Circle: back" :
					                                   "Up/Down: select   Left/Right: change   X: use global value   Circle: back   L1/R1: other page";
					s_snapshot.rows = s_rows;
					s_snapshot.selected = s_selected;
					s_snapshot.running = s_game_running;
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
			if (!s_game_running)
			{
				// (AI-assisted) Library page: the game is not running; VMManager reads the file when it starts.
				ProbeLog("Game settings: saved %s (game not running)\n", s_game_ini->GetFileName().c_str());
				s_status = std::string(what) + " - saved for this game; applies when it starts.";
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
				// These do not wait for a game.
				const std::string_view key = option.key;
				if ((key == "Theme" || key == "CoverStyle" || key == "StartupFilm" || key == "LoadingBar") && s_status.rfind("Could not", 0) != 0)
					s_status = std::string(option.label) + ": " + option.choices[static_cast<size_t>(index)].label;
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
				s_game_ini->DeleteValue(Patch::PATCHES_CONFIG_SECTION, Patch::PATCH_ENABLE_CONFIG_KEY);
				s_game_ini->DeleteValue(Patch::PATCHES_CONFIG_SECTION, Patch::PATCH_DISABLE_CONFIG_KEY);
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

	namespace
	{
		bool OpenGameScope(const std::string& serial, u32 crc, std::string title, bool running)
		{
			if (crc == 0)
			{
				ProbeLog("Game settings: no game CRC for '%s', page not opened\n", serial.c_str());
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
			s_game_title = std::move(title);
			s_game = {serial, crc};
			s_game_running = running;
			char id[64];
			std::snprintf(id, sizeof(id), "%s  (CRC %08X)", serial.empty() ? "no serial" : serial.c_str(), crc);
			s_game_id = id;
			s_patches.clear();
			u32 unlabelled = 0;
			for (const Patch::PatchInfo& info : Patch::GetPatchInfo(serial, crc, false, false, &unlabelled))
				s_patches.push_back({info.name, info.description, Patch::IsGloballyToggleablePatch(info)});
			s_pending_delete_slot = 0;
			s_start_slot = 0;
			s_scope = Scope::Game;
			s_status.clear();
			s_selected = 0;
			BuildRows();
			ProbeLog("Game settings: page opened for %s, file %s, %zu patch(es)%s\n", s_game_id.c_str(), path.c_str(),
				s_patches.size(), running ? "" : " (from the library, game not running)");
			Publish();
			return true;
		}
	} // namespace

	bool OpenGame(const std::string& title)
	{
		return OpenGameScope(VMManager::GetDiscSerial(), VMManager::GetDiscCRC(), title.empty() ? VMManager::GetTitle(true) : title, true);
	}

	bool OpenGameFor(const std::string& serial, u32 crc, const std::string& title)
	{
		return OpenGameScope(serial, crc, title, false);
	}

	bool IsGameOpen()
	{
		return s_scope == Scope::Game;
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
		if (const unsigned slot = s_rows[s_selected].state_slot; slot != 0 && (input == Input::Confirm || input == Input::Next || input == Input::Reset))
		{
			// (AI-assisted) A save state: Cross starts the game there (library only), Square deletes it, the second time.
			const bool asked = std::exchange(s_pending_delete_slot, 0u) == slot;
			s_pending_action = false;
			if (!PS4SaveStates::SlotUsed(s_game, slot))
				s_status = "Slot " + std::to_string(slot) + " is empty.";
			else if (input != Input::Reset && s_game_running)
				s_status = "Load it with Load state in the emulator menu.";
			else if (input != Input::Reset)
				s_start_slot = slot;
			else if (!asked)
			{
				s_status = "Press Square again to delete save state slot " + std::to_string(slot) + ".";
				s_pending_delete_slot = slot;
			}
			else
			{
				std::string message;
				PS4SaveStates::DeleteSlot(s_game, slot, &message);
				s_status = message;
				ProbeLog("Game settings: delete state slot=%u %s\n", slot, message.c_str());
				BuildRows();
			}
			Publish();
			return true;
		}
		if (input == Input::Next)
		{
			// (AI-assisted) Themes: Cross goes to the next value (after the last one the first again); on the
			// other rows it means the same as in Classic, but resetting everything asks first.
			const Row& row = s_rows[s_selected];
			if (row.action && !s_pending_action)
			{
				s_pending_action = true;
				s_status = s_scope == Scope::Global ? "Press Cross again to reset all settings." :
				                                      "Press Cross again to clear all settings for this game.";
				Publish();
				return true;
			}
			if (row.option >= 0)
			{
				const Option& option = Options()[static_cast<size_t>(row.option)];
				int index = s_scope == Scope::Game && s_game_ini ? ReadIndex(option, *s_game_ini) : -1;
				if (index < 0)
					index = BaseIndex(option);
				const int last = static_cast<int>(option.choices.size()) - 1;
				ChangeOption(static_cast<size_t>(row.option), index >= last ? -last : 1);
				BuildRows();
				Publish();
				return true;
			}
			input = row.patch >= 0 ? Input::Right : Input::Confirm;
		}
		else if (input == Input::Reset)
		{
			if (s_rows[s_selected].option < 0 && s_rows[s_selected].patch < 0)
				return true;
			input = Input::Confirm;
		}
		s_pending_action = false;
		if (input != Input::Confirm)
			s_pending_delete_slot = 0;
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

			case Input::NextGroup:
			case Input::PreviousGroup:
			{
				// The first row of each group, going round.
				std::vector<size_t> starts;
				for (size_t i = 0; i + 1 < s_rows.size(); i++)
				{
					if (s_rows[i].header && selectable(i + 1))
						starts.push_back(i + 1);
				}
				if (starts.empty())
					break;
				size_t group = 0;
				while (group + 1 < starts.size() && starts[group + 1] <= s_selected)
					group++;
				s_selected = starts[(group + (input == Input::NextGroup ? 1 : starts.size() - 1)) % starts.size()];
				break;
			}

			case Input::Next: // became one of the others above
			case Input::Reset:
				break;

			case Input::Left:
			case Input::Right:
				if (s_rows[s_selected].option >= 0)
				{
					ChangeOption(static_cast<size_t>(s_rows[s_selected].option), input == Input::Left ? -1 : 1);
					BuildRows();
				}
				else if (s_rows[s_selected].patch >= 0)
				{
					TogglePatch(s_patches[static_cast<size_t>(s_rows[s_selected].patch)]);
					BuildRows();
				}
				break;

			case Input::Confirm:
				if (s_rows[s_selected].patch >= 0)
					ResetPatch(s_patches[static_cast<size_t>(s_rows[s_selected].patch)]);
				else if (s_rows[s_selected].action)
					ResetAll();
				else if (s_rows[s_selected].option >= 0)
					ResetOption(static_cast<size_t>(s_rows[s_selected].option));
				BuildRows();
				break;
		}
		Publish();
		return true;
	}

	unsigned TakeStartSlot() { return std::exchange(s_start_slot, 0u); }

	bool IsActionSelected() { return s_scope != Scope::None && s_selected < s_rows.size() && s_rows[s_selected].action; }

	std::shared_ptr<const PS4Theme::Settings> ThemeView()
	{
		std::lock_guard<std::mutex> lock(s_snapshot_lock);
		return s_theme_view;
	}

	bool Render()
	{
		if (PS4GameMenu::ThemeOnScreen())
			return false; // the theme draws ThemeView()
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

			// Save state rows have no values to step through.
			const std::string value = selected ? (row.state_slot != 0 ? row.value + (snap.running ? "   Square: delete" : "   X: start   Square: delete") :
			                                                            "<  " + row.value + "  >") :
			                                     row.value;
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
