// SPDX-License-Identifier: GPL-3.0+
// (AI-assisted) Uses the same Vulkan/ImGui presentation as the in-game HUD.
#include "GameMenu.h"
#include "Achievements.h"
#include "Config.h"
#include "Host.h"
#include "InGameMenuState.h"
#include "MenuArtPS4.h"
#include "MenuThemes.h"
#include "PhysicalDisc.h"
#include "CoverDownload.h"
#include "DiscCopyPS4.h"
#include "ReleaseCheck.h"
#include "RemoteControlPS4.h"
#include "SaveStateSlotsPS4.h"
#include "SettingsPS4.h"
#include "SmbPS4.h"
#include "ps4/core/ThreadAffinityPS4.h"
#include "GameDatabase.h"
#include "GameList.h"
#include "CDVD/IsoFileFormats.h"
#include "CDVD/CDVD.h"
#include "CDVD/CDVDcommon.h"
#include "common/Error.h"
#include "MTGS.h"
#include "GS/GS.h"
#include "GS/Renderers/Common/GSDevice.h"
#include "common/Threading.h"
#include "common/Timer.h"
#include "imgui.h"
#include "imgui_internal.h"
#include "stb_image.h"
#include <orbis/Pad.h>
#include <orbis/AudioOut.h>
#include <orbis/Sysmodule.h>
#include <orbis/SystemService.h>
#include <orbis/UserService.h>
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cfloat>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <map>
#include <memory>
#include <mutex>
#include <pthread.h>
#include <sys/stat.h>
#include <utility>
#include <vector>

extern void ProbeLog(const char* format, ...);
extern void ServiceRemoteScreenshot(); // main.cpp (AI-assisted): remote test link

namespace PS4GameMenu
{
	namespace
	{
		// (AI-assisted) PS4SX2's own folder plus Phoenix 02.00's folder, so games need not be moved.
		constexpr const char* GameDirectories[] = {"/data/PS4SX2/roms", "/data/PS4SX2/games"};
		constexpr const char* CoversDirectory = CoverCacheDirectory; // CoverDownload.h
		constexpr const char* FavoritesFile = "/data/PS4SX2/favorites.txt";
		constexpr const char* RecentFile = "/data/PS4SX2/recent.txt";
		// (AI-assisted) The page a game was started from, and its path, so the menu reopens there after the game.
		constexpr const char* LaunchPageFile = "/data/PS4SX2/menu-return.txt";
		// (AI-assisted) "<unix time>|<path>" for every started game, newest first.
		constexpr const char* LastPlayedFile = "/data/PS4SX2/last-played.txt";
		// (AI-assisted) A physical disc in Recent/Favorites: "disc:<SERIAL>|<title>" (no file path to point at).
		constexpr const char* DiscEntryPrefix = "disc:";
		bool IsDiscEntry(const std::string& path) { return path.rfind(DiscEntryPrefix, 0) == 0; }
		std::string MakeDiscEntry(const std::string& serial, const std::string& title)
		{
			return std::string(DiscEntryPrefix) + serial + "|" + title;
		}
		void SplitDiscEntry(const std::string& entry, std::string& serial, std::string& title)
		{
			const size_t bar = entry.find('|');
			serial = entry.substr(5, bar == std::string::npos ? std::string::npos : bar - 5);
			title = bar == std::string::npos ? serial : entry.substr(bar + 1);
		}
		constexpr const char* UiAssetsDirectory = "/app0/resources/ui";
		constexpr const char* IntroDirectory = "/app0/resources/intro";
		constexpr size_t GridColumns = 4;
		constexpr size_t VisibleRows = 2;
		constexpr size_t VisibleItems = GridColumns * VisibleRows;
		enum class LibraryView : unsigned
		{
			Library,
			Disc,
			Recent,
			Favorites,
			Settings,
			Local,   // (AI-assisted) games on this PS4; only in themes that show it
			Network, // (AI-assisted) games on the share; only in themes that show it
		};
		constexpr unsigned ViewCount = 5; // pages of the Classic menu
		static_assert(static_cast<unsigned>(LibraryView::Library) == static_cast<unsigned>(PS4Theme::Page::Library) &&
					  static_cast<unsigned>(LibraryView::Disc) == static_cast<unsigned>(PS4Theme::Page::Disc) &&
					  static_cast<unsigned>(LibraryView::Recent) == static_cast<unsigned>(PS4Theme::Page::Recent) &&
					  static_cast<unsigned>(LibraryView::Favorites) == static_cast<unsigned>(PS4Theme::Page::Favorites) &&
					  static_cast<unsigned>(LibraryView::Settings) == static_cast<unsigned>(PS4Theme::Page::Settings) &&
					  static_cast<unsigned>(LibraryView::Local) == static_cast<unsigned>(PS4Theme::Page::Local) &&
					  static_cast<unsigned>(LibraryView::Network) == static_cast<unsigned>(PS4Theme::Page::Network));
		struct CoverImage
		{
			std::string path;
			int width = 0;
			int height = 0;
			std::vector<unsigned char> pixels;
		};
		struct Item
		{
			std::string name;
			std::string path;
			std::shared_ptr<CoverImage> cover;
			bool favorite = false;
			std::string serial;
			GamePlatform platform = GamePlatform::Unknown;
			bool network = false; // (AI-assisted) game on the SMB share (smb:// path)
			bool cover_tried = false; // (AI-assisted) a download for this entry already ran this session
			u32 crc = 0; // (AI-assisted) ELF CRC from the image (game settings file name); 0 = not read yet
			u64 size = 0; // (AI-assisted) bytes, 0 = unknown
		};
		struct CoverTexture
		{
			std::shared_ptr<CoverImage> source;
			ImTextureData* texture = nullptr;
		};
		struct DiscProbe
		{
			pthread_t thread{};
			bool active = false;
			std::atomic<bool> done{false};
			std::unique_ptr<PS4Disc::Reader> reader;
			std::string error;
			bool Start()
			{
				if (active) return false;
				reader.reset();
				error.clear();
				done.store(false, std::memory_order_relaxed);
				const int result = pthread_create(&thread, nullptr, [](void* context) -> void* {
					auto* probe = static_cast<DiscProbe*>(context);
					probe->reader = PS4Disc::Reader::Open(probe->error);
					probe->done.store(true, std::memory_order_release);
					return nullptr;
				}, this);
				active = result == 0;
				if (!active) error = "Could not start disc detection.";
				return active;
			}
			bool Collect()
			{
				if (!active || !done.load(std::memory_order_acquire)) return false;
				pthread_join(thread, nullptr);
				active = false;
				return true;
			}
			~DiscProbe() { if (active) pthread_join(thread, nullptr); }
		};
		// (AI-assisted) Lists the SMB share (SmbPS4.cpp) on a detached worker. Static storage, so the
		// worker may outlive Select() when the user starts a game while the server is still answering.
		struct NetworkScan
		{
			std::atomic<bool> active{false};
			std::atomic<bool> done{false};
			PS4Smb::ScanResult result;
			bool Start()
			{
				if (active.load(std::memory_order_acquire))
					return false;
				done.store(false, std::memory_order_relaxed);
				pthread_attr_t attr;
				pthread_attr_init(&attr);
				pthread_attr_setstacksize(&attr, 1024 * 1024);
				pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
				pthread_t thread{};
				active.store(true, std::memory_order_release);
				const int rc = pthread_create(&thread, &attr, [](void* context) -> void* {
					PS4ThreadAffinity::ConfineCurrentThreadToHelperCores("PS4 SMB scan");
					auto* scan = static_cast<NetworkScan*>(context);
					scan->result = PS4Smb::Scan();
					scan->done.store(true, std::memory_order_release);
					return nullptr;
				}, this);
				pthread_attr_destroy(&attr);
				if (rc != 0)
				{
					active.store(false, std::memory_order_release);
					ProbeLog("Game menu: network scan thread failed (%d)\n", rc);
				}
				return rc == 0;
			}
			bool Collect()
			{
				if (!active.load(std::memory_order_acquire) || !done.load(std::memory_order_acquire))
					return false;
				active.store(false, std::memory_order_release);
				return true;
			}
		};
		NetworkScan s_network_scan;
		// (AI-assisted) Settings > Cover style: 3D box covers (covers/3d/*.png) before the flat ones.
		bool s_cover_style_3d = false;
		bool ReadCoverStyle3D()
		{
			return Host::GetBaseIntSettingValue("PS4SX2", "CoverStyle", 0) == 1;
		}
		bool IsCover3D(const std::shared_ptr<CoverImage>& cover);
		struct UiImage
		{
			std::string name;
			std::shared_ptr<CoverImage> source;
		};
		// Only accessed by GS callbacks. The CPU owns a separate list for selection.
		std::vector<Item> s_items;
		size_t s_selected = 0;
		bool s_visible = false;
		bool s_connected = false;
		bool s_sidebar_focused = false;
		bool s_exit_dialog_visible = false;
		bool s_exit_confirm = false;
		LibraryView s_library_view = LibraryView::Library;
		bool s_loading_visible = false;
		bool s_loading_carousel = false;
		bool s_loading_bar = true; // Settings > Loading bar
		unsigned s_loading_progress = 0;
		float s_loading_carousel_phase = 0.0f;
		std::string s_loading_status;
		bool s_intro_visible = false;
		std::shared_ptr<CoverImage> s_intro_frame;
		ImTextureData* s_intro_texture = nullptr;
		// One atomic snapshot shared by CPU and GS; field widths are defined
		// in InGameMenuState.h so publication and rendering stay consistent.
		std::atomic<unsigned> s_in_game_state{0};
		// (AI-assisted) Disc -> ISO copy for the Disc page (CPU writes, GS reads): running, and progress in 1/1000.
		std::atomic<bool> s_disc_copy_active{false};
		std::atomic<unsigned> s_disc_copy_permille{0};
		// (AI-assisted) Save/Load state rows: the slot's age and the last result (CPU thread writes).
		std::mutex s_in_game_text_mutex;
		std::string s_in_game_save_info;
		std::string s_in_game_load_info;
		std::string s_in_game_status;
		std::string s_status;
		std::vector<CoverTexture> s_cover_textures;
		std::vector<UiImage> s_ui_images;

		// --- (AI-assisted) Menu themes ------------------------------------------------------------
		// CPU thread.
		PS4Theme::Id s_theme = PS4Theme::Id::Classic;
		bool s_covers_by_path = false; // covers are only looked up; the theme's worker loads them when they are shown
		PS4Theme::Launcher s_launcher; // what the next frame shows; Present fills in the rest
		PS4Theme::Game s_launched;     // the started game, for the loading screen and the pause menu
		unsigned s_continue_slot = 0;
		std::string s_continue_text;
		std::array<std::string, 5> s_in_game_slots, s_in_game_slot_pictures;
		bool s_in_game_shown = false;
		bool s_in_game_art = false; // the pause menu has loaded pictures
		bool s_time_zone_known = false;
		int s_time_zone_minutes = 0;
		struct SavedState
		{
			unsigned slot;
			u32 crc;
			long long when;
		};
		std::map<std::string, std::vector<SavedState>> s_saved_states; // by serial, newest first
		std::map<std::string, unsigned> s_own_settings;                // by serial
		std::vector<std::pair<std::string, long long>> s_last_played;  // by path
		// GS thread.
		PS4Theme::Id s_gs_theme = PS4Theme::Id::Classic;
		PS4Theme::Launcher s_gs_launcher;
		PS4Theme::Pause s_gs_pause;
		PS4Theme::Loading s_gs_loading;
		bool s_gs_time_set = false;
		std::atomic<bool> s_gs_animating{false};

		std::shared_ptr<CoverImage> LoadImageFile(const std::string& image_path, const char* kind, bool log_success = true)
		{
			int width = 0, height = 0, channels = 0;
			unsigned char* decoded = stbi_load(image_path.c_str(), &width, &height, &channels, 4);
			if (!decoded || width <= 0 || height <= 0 || static_cast<size_t>(width) * static_cast<size_t>(height) > 8 * 1024 * 1024)
			{
				if (decoded)
					stbi_image_free(decoded);
				ProbeLog("Game menu: invalid or oversized %s %s\n", kind, image_path.c_str());
				return {};
			}
			auto cover = std::make_shared<CoverImage>();
			cover->path = image_path;
			cover->width = width;
			cover->height = height;
			cover->pixels.assign(decoded, decoded + static_cast<size_t>(width) * static_cast<size_t>(height) * 4);
			stbi_image_free(decoded);
			if (log_success)
				ProbeLog("Game menu: %s loaded %s (%dx%d)\n", kind, image_path.c_str(), width, height);
			return cover;
		}

		std::shared_ptr<CoverImage> OpenCover(const std::string& image_path, const char* kind)
		{
			if (!s_covers_by_path)
				return LoadImageFile(image_path, kind);
			auto cover = std::make_shared<CoverImage>();
			cover->path = image_path;
			return cover;
		}

		std::shared_ptr<CoverImage> LoadCover(const std::string& name)
		{
			const size_t dot = name.find_last_of('.');
			if (dot == std::string::npos)
				return {};
			const std::string stem = name.substr(0, dot);
			if (s_cover_style_3d)
			{
				const std::string candidate = std::string(Cover3DCacheDirectory) + "/" + stem + ".png";
				struct stat info{};
				if (stat(candidate.c_str(), &info) == 0 && S_ISREG(info.st_mode) && info.st_size > 0)
					return OpenCover(candidate, "3D cover");
			}
			const char* const extensions[] = {".png", ".jpg", ".jpeg", ".PNG", ".JPG", ".JPEG"};
			for (const char* extension : extensions)
			{
				const std::string candidate = std::string(CoversDirectory) + "/" + stem + extension;
				struct stat info{};
				if (stat(candidate.c_str(), &info) == 0 && S_ISREG(info.st_mode) && info.st_size > 0)
					return OpenCover(candidate, "cover");
			}
			return {};
		}

		bool IsCover3D(const std::shared_ptr<CoverImage>& cover)
		{
			return cover && cover->path.rfind(std::string(Cover3DCacheDirectory) + "/", 0) == 0;
		}

		// xlenore has no 3D cover for this entry (a 404 remembered by the downloader).
		bool Cover3DMissing(const std::string& cache_name)
		{
			struct stat info{};
			return stat((std::string(Cover3DCacheDirectory) + "/" + cache_name + ".no3d").c_str(), &info) == 0;
		}

		// Read the disc serial from the image instead of guessing from its display
		// name. This keeps automatic cover downloads working for ISO, BIN and CHD.
		void ReadImageInfo(Item& item)
		{
			if (item.path.empty())
				return;
			GameList::Entry entry;
			if (!GameList::PopulateEntryFromPath(item.path, &entry))
			{
				ProbeLog("Game menu: metadata unavailable for %s\n", item.path.c_str());
				return;
			}
			item.platform = entry.type == GameList::EntryType::PS1Disc ? GamePlatform::PS1 :
				entry.type == GameList::EntryType::PS2Disc ? GamePlatform::PS2 : GamePlatform::Unknown;
			item.serial = entry.serial;
			item.crc = entry.crc;
			std::transform(item.serial.begin(), item.serial.end(), item.serial.begin(), [](unsigned char c) {
				return static_cast<char>(std::toupper(c));
			});
			ProbeLog("Game menu: image metadata %s -> serial=%s platform=%s\n", item.path.c_str(), item.serial.c_str(),
				item.platform == GamePlatform::PS1 ? "PS1" : item.platform == GamePlatform::PS2 ? "PS2" : "unknown");
		}

		void LoadUiAssets()
		{
			if (!s_ui_images.empty())
				return;
			static constexpr const char* names[] = {
				"menu_logo", "menu_biblioteca", "menu_disc", "menu_recentes", "menu_favoritos", "menu_configuracoes", "status_controle",
				"controle_x", "controle_bola", "controle_options", "controle_touchpad", "controle_quadrado", "controle_triangulo", "controle_l1", "controle_r1",
				"navegacao_esquerda", "navegacao_direita", "loading_carousel_1", "loading_carousel_2",
				"loading_carousel_3", "loading_carousel_4"};
			for (const char* name : names)
			{
				const std::string path = std::string(UiAssetsDirectory) + "/" + name + ".png";
				s_ui_images.push_back({name, LoadImageFile(path, "UI asset")});
			}
			// (AI-assisted) Reuse the package background at runtime so the PS4 tile
			// and emulator loading screen always show the exact same artwork.
			s_ui_images.push_back({"loading_background", LoadImageFile("/app0/sce_sys/pic1.png", "loading background")});
			ProbeLog("Game menu: loaded %zu UI button assets\n", s_ui_images.size());
		}

		std::shared_ptr<CoverImage> FindUiAsset(const char* name)
		{
			for (const UiImage& image : s_ui_images)
				if (image.name == name)
					return image.source;
			return {};
		}

		void ClearCoverTextures()
		{
			for (CoverTexture& cover : s_cover_textures)
			{
				if (!cover.texture)
					continue;
				if (GSTexture* texture = static_cast<GSTexture*>(cover.texture->BackendUserData); texture && g_gs_device)
					g_gs_device->Recycle(texture);
				if (ImGui::GetCurrentContext())
					ImGui::UnregisterUserTexture(cover.texture);
				delete cover.texture;
			}
			s_cover_textures.clear();
		}

		void ClearIntroTexture()
		{
			if (!s_intro_texture)
				return;
			if (GSTexture* texture = static_cast<GSTexture*>(s_intro_texture->BackendUserData); texture && g_gs_device)
				g_gs_device->Recycle(texture);
			if (ImGui::GetCurrentContext())
				ImGui::UnregisterUserTexture(s_intro_texture);
			delete s_intro_texture;
			s_intro_texture = nullptr;
		}

		ImTextureData* GetIntroTexture()
		{
			if (s_intro_texture || !s_intro_frame)
				return s_intro_texture;
			s_intro_texture = new ImTextureData();
			s_intro_texture->Create(ImTextureFormat_RGBA32, s_intro_frame->width, s_intro_frame->height);
			std::memcpy(s_intro_texture->Pixels, s_intro_frame->pixels.data(), s_intro_frame->pixels.size());
			s_intro_texture->UseColors = true;
			ImGui::RegisterUserTexture(s_intro_texture);
			return s_intro_texture;
		}

		ImTextureData* GetCoverTexture(const std::shared_ptr<CoverImage>& source)
		{
			if (!source || source->pixels.empty())
				return nullptr;
			for (const CoverTexture& cover : s_cover_textures)
			{
				if (cover.source && cover.source->path == source->path)
					return cover.texture;
			}
			auto* texture = new ImTextureData();
			texture->Create(ImTextureFormat_RGBA32, source->width, source->height);
			std::memcpy(texture->Pixels, source->pixels.data(), source->pixels.size());
			texture->UseColors = true;
			ImGui::RegisterUserTexture(texture);
			s_cover_textures.push_back({source, texture});
			return texture;
		}

		std::vector<Item> Scan()
		{
			std::vector<Item> items;
			for (const char* directory : GameDirectories)
			{
				DIR* dir = opendir(directory);
				if (!dir)
					continue;
				const size_t before = items.size();
				while (dirent* entry = readdir(dir))
				{
					const std::string name(entry->d_name);
					const size_t dot = name.find_last_of('.');
					if (name.empty() || name[0] == '.' || dot == std::string::npos)
						continue;
					std::string extension = name.substr(dot);
					std::transform(extension.begin(), extension.end(), extension.begin(),
						[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
					if (extension != ".iso" && extension != ".bin" && extension != ".chd")
						continue;
					const std::string path = std::string(directory) + "/" + name;
					struct stat info{};
					if (stat(path.c_str(), &info) == 0 && S_ISREG(info.st_mode) && info.st_size > 0)
					{
						// "SLES_528.22.Prince of Persia.iso" is shown without the serial, like the games on the network.
						const std::string title = PS4Smb::GameFromPath(path).title;
						Item item{title, path, LoadCover(name), false, {}};
						if (title + name.substr(dot) != name && (!item.cover || (s_cover_style_3d && !IsCover3D(item.cover))))
						{
							if (auto cover = LoadCover(title + ".iso")) // downloaded covers have the title as their name
								item.cover = std::move(cover);
						}
						item.size = static_cast<u64>(info.st_size);
						ReadImageInfo(item);
						if (!item.cover && !item.serial.empty())
							item.cover = LoadCover(item.serial + ".iso");
						items.push_back(std::move(item));
					}
				}
				closedir(dir);
				ProbeLog("Game menu: found %zu .iso/.bin/.chd files in %s\n", items.size() - before, directory);
			}
			std::sort(items.begin(), items.end(), [](const Item& a, const Item& b) { return a.name < b.name; });
			return items;
		}

		bool ContainsPath(const std::vector<std::string>& paths, const std::string& path)
		{
			return std::find(paths.begin(), paths.end(), path) != paths.end();
		}

		std::vector<std::string> LoadPathList(const char* filename)
		{
			std::vector<std::string> paths;
			FILE* file = std::fopen(filename, "rb");
			if (!file)
				return paths;
			char line[1024];
			while (std::fgets(line, sizeof(line), file))
			{
				std::string path(line);
				while (!path.empty() && (path.back() == '\n' || path.back() == '\r'))
					path.pop_back();
				if (!path.empty() && !ContainsPath(paths, path))
					paths.push_back(std::move(path));
			}
			std::fclose(file);
			return paths;
		}

		bool SavePathList(const char* filename, const std::vector<std::string>& paths)
		{
			const std::string temporary = std::string(filename) + ".tmp";
			FILE* file = std::fopen(temporary.c_str(), "wb");
			if (!file)
				return false;
			bool success = true;
			for (const std::string& path : paths)
				success = success && std::fprintf(file, "%s\n", path.c_str()) >= 0;
			success = std::fclose(file) == 0 && success;
			if (success)
				success = std::rename(temporary.c_str(), filename) == 0;
			if (!success)
				std::remove(temporary.c_str());
			return success;
		}

		Item DiscEntryItem(const std::string& entry)
		{
			std::string serial, title;
			SplitDiscEntry(entry, serial, title);
			Item item{title + " (disc)", entry, LoadCover(serial + ".iso"), false};
			if (!item.cover)
				item.cover = LoadCover(title + ".iso");
			item.serial = serial;
			item.platform = GamePlatform::PS2;
			return item;
		}

		// --- (AI-assisted) What the themes show about a game ---------------------------------------
		// Reads the save states, the games' own settings and when each game was last played.
		void LoadPlayerData()
		{
			s_saved_states.clear();
			s_own_settings.clear();
			s_last_played.clear();
			if (DIR* dir = opendir(EmuFolders::Savestates.c_str()))
			{
				while (const dirent* entry = readdir(dir))
				{
					// "<SERIAL> (<CRC, 8 digits>).<slot, 2 digits>.p2s"
					const std::string name = entry->d_name;
					const size_t bracket = name.rfind(" (");
					if (bracket == std::string::npos || bracket == 0 || name.size() != bracket + 18 ||
						name.compare(bracket + 10, 2, ").") != 0 || name.compare(bracket + 14, 4, ".p2s") != 0)
						continue;
					const unsigned slot = static_cast<unsigned>(std::strtoul(name.substr(bracket + 12, 2).c_str(), nullptr, 10));
					struct stat info{};
					if (slot < 1 || slot > SaveStateSlots || stat((EmuFolders::Savestates + "/" + name).c_str(), &info) != 0 || info.st_size <= 0)
						continue;
					const u32 crc = static_cast<u32>(std::strtoul(name.substr(bracket + 2, 8).c_str(), nullptr, 16));
					s_saved_states[name.substr(0, bracket)].push_back({slot, crc, static_cast<long long>(info.st_mtime)});
				}
				closedir(dir);
			}
			for (auto& [serial, states] : s_saved_states)
				std::sort(states.begin(), states.end(), [](const SavedState& a, const SavedState& b) { return a.when > b.when; });
			if (DIR* dir = opendir(EmuFolders::GameSettings.c_str()))
			{
				while (const dirent* entry = readdir(dir))
				{
					// "<SERIAL>_<CRC, 8 digits>.ini": one line per setting
					const std::string name = entry->d_name;
					if (name.size() < 14 || name[name.size() - 13] != '_' || name.compare(name.size() - 4, 4, ".ini") != 0)
						continue;
					FILE* file = std::fopen((EmuFolders::GameSettings + "/" + name).c_str(), "rb");
					if (!file)
						continue;
					unsigned count = 0;
					char line[512];
					while (std::fgets(line, sizeof(line), file))
						count += line[0] != ';' && line[0] != '#' && line[0] != '[' && std::strchr(line, '=') ? 1 : 0;
					std::fclose(file);
					s_own_settings[name.substr(0, name.size() - 13)] = count;
				}
				closedir(dir);
			}
			for (const std::string& line : LoadPathList(LastPlayedFile))
			{
				const size_t bar = line.find('|');
				if (bar != std::string::npos && bar + 1 < line.size())
					s_last_played.emplace_back(line.substr(bar + 1), std::strtoll(line.c_str(), nullptr, 10));
			}
		}

		// The name a game has in recent.txt.
		std::string RecentName(const Item& item)
		{
			return item.path == PS4Disc::DevicePath ? MakeDiscEntry(item.serial, item.name) : item.path;
		}

		void SaveLastPlayed(const Item& item)
		{
			const std::string name = RecentName(item);
			s_last_played.erase(std::remove_if(s_last_played.begin(), s_last_played.end(),
									[&](const auto& entry) { return entry.first == name; }), s_last_played.end());
			s_last_played.insert(s_last_played.begin(), {name, static_cast<long long>(std::time(nullptr))});
			if (s_last_played.size() > 200)
				s_last_played.resize(200);
			std::vector<std::string> lines;
			for (const auto& [path, when] : s_last_played)
				lines.push_back(std::to_string(when) + "|" + path);
			if (!SavePathList(LastPlayedFile, lines))
				ProbeLog("Game menu: could not save the last played times\n");
		}

		PS4Theme::Game ToThemeGame(const Item& item)
		{
			PS4Theme::Game game;
			game.title = item.name;
			game.serial = item.serial;
			game.path = item.path;
			if (item.path.empty())
				return game; // a message
			if (item.cover)
			{
				game.cover = item.cover->path;
				game.cover_3d = IsCover3D(item.cover);
			}
			game.favorite = item.favorite;
			game.network = item.network;
			game.disc = item.path == PS4Disc::DevicePath || IsDiscEntry(item.path);
			if (item.size > 0)
			{
				char text[32];
				const double megabytes = static_cast<double>(item.size) / (1024.0 * 1024.0);
				std::snprintf(text, sizeof(text), megabytes >= 1000.0 ? "%.1f GB" : "%.0f MB",
					megabytes >= 1000.0 ? megabytes / 1024.0 : megabytes);
				game.size = text;
			}
			const std::string name = RecentName(item);
			const auto played = std::find_if(s_last_played.begin(), s_last_played.end(), [&](const auto& entry) { return entry.first == name; });
			if (played != s_last_played.end())
				game.last = PS4SaveStates::TimeAgo(played->second);
			if (item.serial.empty() || item.platform == GamePlatform::PS1)
				return game;
			if (const auto states = s_saved_states.find(item.serial); states != s_saved_states.end())
			{
				for (const SavedState& state : states->second)
				{
					if (item.crc == 0 || state.crc == item.crc)
						game.saves.push_back({state.slot, PS4SaveStates::TimeAgo(state.when)});
				}
			}
			if (const auto own = s_own_settings.find(item.serial); own != s_own_settings.end())
				game.own_settings = own->second;
			return game;
		}

		void ReadTimeZone()
		{
			// SystemService parameters: 4 = time zone in minutes, 5 = summer time.
			int32_t zone = 0, summer = 0;
			const int32_t zone_result = sceSystemServiceParamGetInt(4, &zone);
			const int32_t summer_result = sceSystemServiceParamGetInt(5, &summer);
			s_time_zone_known = zone_result == 0 && zone >= -24 * 60 && zone <= 24 * 60;
			s_time_zone_minutes = zone + (summer_result == 0 && summer == 1 ? 60 : 0);
			ProbeLog("Game menu: time zone result=%#x/%#x minutes=%d summer=%d\n", zone_result, summer_result, zone, summer);
		}
		int LocalMinutes()
		{
			if (!s_time_zone_known)
				return -1;
			const long long minutes = static_cast<long long>(std::time(nullptr)) / 60 + s_time_zone_minutes;
			return static_cast<int>((minutes % 1440 + 1440) % 1440);
		}

		PS4Theme::Id ReadTheme()
		{
			return PS4Theme::FromName(Host::GetBaseStringSettingValue("PS4SX2", "Theme", PS4Theme::DefaultName));
		}

		std::vector<Item> BuildView(const std::vector<Item>& library, LibraryView view,
			const std::vector<std::string>& favorites, const std::vector<std::string>& recent)
		{
			s_launcher.library_count = library.size();
			s_launcher.favorite_count = static_cast<size_t>(std::count_if(favorites.begin(), favorites.end(), [&](const std::string& path) {
				return IsDiscEntry(path) || std::any_of(library.begin(), library.end(), [&](const Item& item) { return item.path == path; });
			}));
			std::vector<Item> items;
			if (view == LibraryView::Disc)
			{
				// Detection is asynchronous; the CPU publishes the result when it is ready.
			}
			else if (view == LibraryView::Recent)
			{
				for (const std::string& path : recent)
				{
					if (IsDiscEntry(path))
					{
						items.push_back(DiscEntryItem(path));
						items.back().favorite = ContainsPath(favorites, path);
						continue;
					}
					const auto found = std::find_if(library.begin(), library.end(), [&](const Item& item) { return item.path == path; });
					if (found != library.end())
					{
						items.push_back(*found);
						items.back().favorite = ContainsPath(favorites, path);
					}
				}
			}
			else if (view == LibraryView::Local || view == LibraryView::Network)
			{
				for (const Item& item : library)
				{
					if (item.network != (view == LibraryView::Network))
						continue;
					items.push_back(item);
					items.back().favorite = ContainsPath(favorites, item.path);
				}
			}
			else if (view == LibraryView::Library || view == LibraryView::Favorites)
			{
				for (Item item : library)
				{
					item.favorite = ContainsPath(favorites, item.path);
					if (view != LibraryView::Favorites || item.favorite)
						items.push_back(std::move(item));
				}
				if (view == LibraryView::Favorites)
				{
					for (const std::string& path : favorites)
					{
						if (IsDiscEntry(path))
						{
							items.push_back(DiscEntryItem(path));
							items.back().favorite = true;
						}
					}
				}
			}
			if (items.empty())
			{
				const char* message = view == LibraryView::Disc      ? "No disc detected" :
				                      view == LibraryView::Recent    ? "No recent games" :
				                      view == LibraryView::Favorites ? "No favorite games" :
				                      view == LibraryView::Settings  ? "Press X or Right to open the settings" :
				                                                       "No games found";
				items.push_back({message, {}, {}, false});
			}
			return items;
		}

		void Publish(const std::vector<Item>& items, LibraryView view)
		{
			s_launcher.page = static_cast<PS4Theme::Page>(view);
			if (s_theme != PS4Theme::Id::Classic)
			{
				auto games = std::make_shared<PS4Theme::Games>();
				games->reserve(items.size());
				for (const Item& item : items)
					games->push_back(ToThemeGame(item));
				s_launcher.games = std::move(games);
			}
			MTGS::RunOnGSThread([items, view]() {
				ClearCoverTextures();
				s_items = items;
				s_library_view = view;
				s_loading_visible = false;
				s_loading_carousel = false;
				s_intro_visible = false;
				s_visible = true;
			});
		}

		// The system shows the start background (pic1) until the app has a picture of its own.
		void HideSplash()
		{
			static bool hidden = false;
			if (!std::exchange(hidden, true))
				sceSystemServiceHideSplashScreen();
		}

		void Present(size_t selected, const std::string& status, bool connected, bool sidebar_focused,
			bool exit_dialog_visible, bool exit_confirm)
		{
			if (s_theme != PS4Theme::Id::Classic)
			{
				PS4Theme::Launcher frame = s_launcher;
				frame.theme = s_theme;
				frame.selected = selected;
				frame.status = status.substr(std::min(status.find_first_not_of(' '), status.size()));
				frame.busy = status.size() > 3 && status.compare(status.size() - 3, 3, "...") == 0;
				frame.connected = connected;
				frame.exit_dialog = exit_dialog_visible;
				frame.exit_confirm = exit_confirm;
				frame.copying = frame.page == PS4Theme::Page::Disc && s_disc_copy_active.load(std::memory_order_relaxed);
				frame.copy_progress = static_cast<float>(s_disc_copy_permille.load(std::memory_order_relaxed)) / 1000.0f;
				frame.minutes = LocalMinutes();
				frame.settings = PS4Settings::ThemeView();
				MTGS::RunOnGSThread([frame]() {
					s_gs_theme = frame.theme;
					s_gs_launcher = frame;
					GSPresentCurrentFrame();
				});
				MTGS::WaitGS(false);
				HideSplash();
				return;
			}
			MTGS::RunOnGSThread([selected, status, connected, sidebar_focused, exit_dialog_visible, exit_confirm]() {
				s_gs_theme = PS4Theme::Id::Classic;
				s_connected = connected;
				s_sidebar_focused = sidebar_focused;
				s_exit_dialog_visible = exit_dialog_visible;
				s_exit_confirm = exit_confirm;
				s_selected = selected;
				s_status = status;
				GSPresentCurrentFrame();
			});
			// The PS4 window is surfaceless, so MTGS's generic idle loop does not present.
			// Keep at most one menu frame queued. Transition to the VM needs console testing.
			MTGS::WaitGS(false);
			HideSplash();
		}

		void PresentStartupLoading(unsigned progress, float carousel_phase)
		{
			MTGS::RunOnGSThread([progress, carousel_phase]() {
				s_visible = false;
				s_intro_visible = false;
				s_loading_visible = true;
				s_loading_carousel = true;
				s_loading_progress = std::min(progress, 100u);
				s_loading_carousel_phase = carousel_phase;
				s_loading_status = "Loading...";
				GSPresentCurrentFrame();
			});
			MTGS::WaitGS(false);
		}

		void PresentIntroFrame(const std::shared_ptr<CoverImage>& frame)
		{
			MTGS::RunOnGSThread([frame]() {
				ClearIntroTexture();
				s_intro_frame = frame;
				s_loading_visible = false;
				s_loading_carousel = false;
				s_intro_visible = static_cast<bool>(frame);
				GSPresentCurrentFrame();
			});
			MTGS::WaitGS(false);
		}

		void HideIntro()
		{
			MTGS::RunOnGSThread([]() {
				s_intro_visible = false;
				s_intro_frame.reset();
				ClearIntroTexture();
			});
			MTGS::WaitGS(false);
		}

		class IntroAudio
		{
		public:
			bool Start()
			{
				const std::string path = std::string(IntroDirectory) + "/audio_s16le_48k_stereo.pcm";
				FILE* file = std::fopen(path.c_str(), "rb");
				if (!file)
				{
					ProbeLog("Startup intro: audio file unavailable %s\n", path.c_str());
					return false;
				}
				std::fseek(file, 0, SEEK_END);
				const long bytes = std::ftell(file);
				std::rewind(file);
				if (bytes <= 0 || (bytes % sizeof(int16_t)) != 0)
				{
					std::fclose(file);
					ProbeLog("Startup intro: invalid audio size=%ld\n", bytes);
					return false;
				}
				m_samples.resize(static_cast<size_t>(bytes) / sizeof(int16_t));
				const size_t read = std::fread(m_samples.data(), 1, static_cast<size_t>(bytes), file);
				std::fclose(file);
				if (read != static_cast<size_t>(bytes))
				{
					ProbeLog("Startup intro: short audio read=%zu expected=%ld\n", read, bytes);
					m_samples.clear();
					return false;
				}

				const int module = sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_AUDIOOUT);
				const int init = sceAudioOutInit();
				m_handle = sceAudioOutOpen(ORBIS_USER_SERVICE_USER_ID_SYSTEM, ORBIS_AUDIO_OUT_PORT_TYPE_MAIN,
					0, Grain, 48000, ORBIS_AUDIO_OUT_PARAM_FORMAT_S16_STEREO);
				ProbeLog("Startup intro: audio module=%#x init=%#x open=%#x samples=%zu\n",
					module, init, m_handle, m_samples.size());
				if (m_handle < 0)
					return false;
				int32_t levels[2] = {32768, 32768};
				sceAudioOutSetVolume(m_handle, 0x3, levels);
				pthread_attr_t attr;
				int result = pthread_attr_init(&attr);
				if (result == 0)
				{
					result = pthread_attr_setstacksize(&attr, 256 * 1024);
					if (result == 0)
						result = pthread_create(&m_thread, &attr, ThreadEntry, this);
					pthread_attr_destroy(&attr);
				}
				if (result != 0)
				{
					sceAudioOutClose(m_handle);
					m_handle = -1;
					ProbeLog("Startup intro: audio thread failed=%d\n", result);
					return false;
				}
				m_started = true;
				return true;
			}

			void Finish()
			{
				if (m_started)
				{
					pthread_join(m_thread, nullptr);
					m_started = false;
				}
				if (m_handle >= 0)
				{
					const int result = sceAudioOutClose(m_handle);
					ProbeLog("Startup intro: audio close=%#x\n", result);
					m_handle = -1;
				}
			}

			~IntroAudio() { Finish(); }

		private:
			static constexpr size_t Grain = 512;
			static void* ThreadEntry(void* context)
			{
				static_cast<IntroAudio*>(context)->Run();
				return nullptr;
			}

			void Run()
			{
				alignas(64) int16_t buffer[Grain * 2]{};
				for (size_t offset = 0; offset < m_samples.size(); offset += Grain * 2)
				{
					const size_t count = std::min(Grain * 2, m_samples.size() - offset);
					std::memset(buffer, 0, sizeof(buffer));
					std::memcpy(buffer, m_samples.data() + offset, count * sizeof(int16_t));
					const int result = sceAudioOutOutput(m_handle, buffer);
					if (result < 0)
					{
						ProbeLog("Startup intro: audio output failed=%#x offset=%zu\n", result, offset);
						break;
					}
				}
				sceAudioOutOutput(m_handle, nullptr);
			}

			std::vector<int16_t> m_samples;
			int m_handle = -1;
			pthread_t m_thread{};
			bool m_started = false;
		};

		// (AI-assisted) Decoration only: nothing is loaded meanwhile. Settings > Loading bar and Start-up film.
		void PlayStartupSequence(bool bar, bool film)
		{
			ProbeLog("STAGE: branded startup loading (bar=%s film=%s)\n", bar ? "on" : "off", film ? "on" : "off");
			constexpr double loading_seconds = 2.35;
			Common::Timer loading_timer;
			while (bar)
			{
				const double elapsed = loading_timer.GetTimeSeconds();
				const unsigned progress = static_cast<unsigned>(std::min(elapsed / loading_seconds, 1.0) * 100.0);
				PresentStartupLoading(progress, static_cast<float>(elapsed * 275.0));
				if (elapsed >= loading_seconds)
					break;
				Threading::Sleep(16);
			}

			if (!film)
				return;
			ProbeLog("STAGE: startup intro video\n");
			unsigned frame_count = 0;
			double fps = 0.0;
			const std::string manifest_path = std::string(IntroDirectory) + "/manifest.txt";
			if (FILE* manifest = std::fopen(manifest_path.c_str(), "r"))
			{
				char line[96];
				while (std::fgets(line, sizeof(line), manifest))
				{
					unsigned value = 0;
					double decimal = 0.0;
					if (std::sscanf(line, "frames=%u", &value) == 1)
						frame_count = value;
					else if (std::sscanf(line, "fps=%lf", &decimal) == 1)
						fps = decimal;
				}
				std::fclose(manifest);
			}
			if (frame_count == 0 || frame_count > 300 || fps < 1.0 || fps > 60.0)
			{
				ProbeLog("Startup intro: invalid manifest frames=%u fps=%.3f\n", frame_count, fps);
				HideIntro();
				return;
			}
			char path[160];
			std::snprintf(path, sizeof(path), "%s/frame_%03u.jpg", IntroDirectory, 1u);
			auto frame = LoadImageFile(path, "intro frame", false);
			if (!frame)
			{
				ProbeLog("Startup intro: first frame unavailable; continuing to library\n");
				HideIntro();
				return;
			}
			PresentIntroFrame(frame);
			HideSplash();
			IntroAudio audio;
			audio.Start();
			Common::Timer video_timer;
			for (unsigned index = 2; index <= frame_count; index++)
			{
				std::snprintf(path, sizeof(path), "%s/frame_%03u.jpg", IntroDirectory, index);
				auto next = LoadImageFile(path, "intro frame", false);
				if (!next)
					break;
				const double deadline = static_cast<double>(index - 1) / fps;
				while (video_timer.GetTimeSeconds() < deadline)
					Threading::Sleep(1);
				PresentIntroFrame(next);
			}
			while (video_timer.GetTimeSeconds() < static_cast<double>(frame_count) / fps)
				Threading::Sleep(1);
			audio.Finish();
			HideIntro();
			ProbeLog("Startup intro: finished frames=%u fps=%.3f\n", frame_count, fps);
		}
	} // namespace

	namespace
	{
		std::string s_selected_serial;
	}
	const std::string& SelectedSerial() { return s_selected_serial; }
	const std::string& SelectedTitle() { return s_launched.title; }
	unsigned ContinueSlot() { return s_continue_slot; }
	const std::string& ContinueText() { return s_continue_text; }

	namespace
	{
		// (AI-assisted) D-pad or left stick; up and down go first, as in most menus.
		u32 ReadNavigation(const OrbisPadData& data, bool connected)
		{
			if (!connected)
				return 0;
			constexpr u32 directions[] = {ORBIS_PAD_BUTTON_UP, ORBIS_PAD_BUTTON_DOWN, ORBIS_PAD_BUTTON_LEFT, ORBIS_PAD_BUTTON_RIGHT};
			for (const u32 direction : directions)
			{
				if (data.buttons & direction)
					return direction;
			}
			return data.leftStick.y < 72 ? directions[0] : data.leftStick.y > 184 ? directions[1] :
			       data.leftStick.x < 72 ? directions[2] : data.leftStick.x > 184 ? directions[3] : 0;
		}
	} // namespace

	bool Select(int& pad, std::string& path, GamePlatform& platform)
	{
		s_selected_serial.clear();
		s_continue_slot = 0;
		platform = GamePlatform::Unknown;
		ProbeLog("STAGE: Game menu\n");
		if (!MTGS::WaitForOpen())
		{
			ProbeLog("Game menu: GS initialization failed\n");
			return false;
		}
		// Decode the packaged button artwork on the CPU thread; the GS callback
		// only uploads textures and draws them.
		LoadUiAssets();
		// Keep the system pic1 visible until the first Vulkan frame exists: the bar, the film or the menu itself.
		const bool startup_bar = Host::GetBaseBoolSettingValue("PS4SX2", "LoadingBar", true);
		if (startup_bar)
		{
			PresentStartupLoading(0, 0.0f);
			HideSplash();
		}
		PlayStartupSequence(startup_bar, Host::GetBaseBoolSettingValue("PS4SX2", "StartupFilm", true));
		// (AI-assisted) Query the public release endpoint asynchronously. The
		// launcher remains usable while DNS/HTTPS is in progress.
		PS4Release::Start();
		s_cover_style_3d = ReadCoverStyle3D();
		s_theme = ReadTheme();
		s_covers_by_path = s_theme != PS4Theme::Id::Classic;
		s_launcher = {};
		ProbeLog("Game menu: theme %s\n", PS4Theme::Name(s_theme));
		PS4Theme::SetArtSource(&PS4MenuArt::Source()); // the GS thread is idle here and only uses it with a theme
		ReadTimeZone();
		LoadPlayerData();
		auto library = Scan();
		// (AI-assisted) Games on the SMB share join the library when the background listing finishes.
		std::vector<PS4Smb::Game> network_games;
		std::string network_status;
		const auto append_network_games = [&]() {
			library.erase(std::remove_if(library.begin(), library.end(), [](const Item& item) { return item.network; }),
				library.end());
			for (const PS4Smb::Game& game : network_games)
			{
				Item item;
				item.name = game.title;
				item.path = game.path;
				item.serial = game.serial;
				item.platform = GamePlatform::PS2;
				item.network = true;
				item.size = game.size;
				item.cover = LoadCover(game.file);
				if (!item.cover)
					item.cover = LoadCover(game.title + ".iso");
				if (!item.cover && !item.serial.empty())
					item.cover = LoadCover(item.serial + ".iso");
				library.push_back(std::move(item));
			}
			std::stable_sort(library.begin(), library.end(), [](const Item& a, const Item& b) { return a.name < b.name; });
		};
		// (AI-assisted) The SMB share is read the first time the Library page opens (this fork's choice), not
		// at start-up; the menu now starts on Recent. Recently played network games are shown from
		// their paths until then, so they can be started without waiting for the share.
		bool network_requested = false;
		auto favorites = LoadPathList(FavoritesFile);
		auto recent = LoadPathList(RecentFile);
		const auto seed_recent_network_games = [&]() {
			for (const std::string& recent_path : recent)
			{
				if (!PS4Smb::IsSmbPath(recent_path) ||
					std::any_of(library.begin(), library.end(), [&](const Item& item) { return item.path == recent_path; }))
					continue;
				const PS4Smb::Game game = PS4Smb::GameFromPath(recent_path);
				Item item;
				item.name = game.title;
				item.path = game.path;
				item.serial = game.serial;
				item.platform = GamePlatform::PS2;
				item.network = true;
				item.cover = LoadCover(game.file);
				if (!item.cover)
					item.cover = LoadCover(game.title + ".iso");
				if (!item.cover && !item.serial.empty())
					item.cover = LoadCover(item.serial + ".iso");
				library.push_back(std::move(item));
			}
			std::stable_sort(library.begin(), library.end(), [](const Item& a, const Item& b) { return a.name < b.name; });
		};
		seed_recent_network_games();
		LibraryView view = LibraryView::Recent;
		auto items = BuildView(library, view, favorites, recent);
		Publish(items, view);
		size_t selected = 0;
		OrbisPadData initial{};
		u32 previous = PS4Remote::ReadPad(pad, &initial) == 0 ? initial.buttons : 0;
		PS4Remote::SetState(PS4Remote::State::Menu);
		Common::Timer timer;
		double next_repeat = 0.0, next_pad_open = 0.0, held_since = 0.0;
		u32 held_direction = 0;
		bool start = false;
		bool sidebar_focused = false;
		bool exit_dialog_visible = false;
		bool exit_confirm = false;
		std::string status;
		DiscProbe disc_probe;
		DiscCoverDownload disc_cover;
		DiscCoverDownload library_cover;
		size_t library_cover_index = 0;
		std::string disc_status;
		bool boot_disc_when_ready = false;
		std::string boot_disc_serial, boot_disc_title; // (AI-assisted) a disc started from Recent/Favorites: the one to insert
		LibraryView launch_view = LibraryView::Recent; // (AI-assisted) where X was pressed, saved for the return
		std::string launch_path;
		bool continue_wanted = false;       // (AI-assisted) themes: Cross goes on from the newest save state
		unsigned start_slot = 0;            // (AI-assisted) or from this one, chosen in the list of save states or the game's settings
		std::string slots_path;             // (AI-assisted) the game that s_launcher.slots belongs to
		bool remote_start = false;          // (AI-assisted) started by the remote test link: remote_item, not items[selected]
		Item remote_item;
		std::string remembered[PS4Theme::PageCount]; // (AI-assisted) themes: the chosen game of each page
		// (AI-assisted) Square on the Disc page copies the DVD to /data/PS4SX2/games; the job owns the
		// reader meanwhile, and the Disc page keeps showing the disc being copied.
		PS4DiscCopy::Job disc_copy;
		Item disc_copy_item;
		double next_copy_text = 0.0;
		const auto pump_library_cover = [&]() {
			if (library_cover.Active())
				return;
			while (library_cover_index < library.size())
			{
				Item& item = library[library_cover_index++];
				// Flat style: entries without a cover. 3D style: also entries with only a flat cover, once.
				const bool wanted = !item.cover || (s_cover_style_3d && !IsCover3D(item.cover) && !Cover3DMissing(item.name));
				if (!wanted || item.cover_tried || item.serial.empty())
					continue;
				item.cover_tried = true;
				if (library_cover.Start(item.serial, item.name, item.platform, s_cover_style_3d))
				{
					ProbeLog("Game menu: queued cover serial=%s title=%s\n", item.serial.c_str(), item.name.c_str());
					return;
				}
			}
		};
		const auto probe_disc = [&](bool boot) {
			if (disc_probe.active) return;
			boot_disc_when_ready = boot;
			const bool started = disc_probe.Start();
			items = {{started ? "Checking physical DVD..." : "Disc detection failed", {}, {}, false}};
			selected = 0;
			Publish(items, view);
			status = started ? "Reading the drive. You can continue browsing." : disc_probe.error;
			disc_status = status;
		};
		const auto set_view = [&](LibraryView next) {
			boot_disc_when_ready = false;
			if (selected < items.size() && !items[selected].path.empty())
				remembered[static_cast<unsigned>(view)] = items[selected].path;
			view = next;
			items = BuildView(library, view, favorites, recent);
			selected = 0;
			if (s_theme != PS4Theme::Id::Classic)
			{
				s_launcher.settings_inside = false;
				const auto last = std::find_if(items.begin(), items.end(),
					[&](const Item& item) { return !item.path.empty() && item.path == remembered[static_cast<unsigned>(view)]; });
				if (last != items.end())
					selected = static_cast<size_t>(last - items.begin());
			}
			Publish(items, view);
			status.clear();
			if (view == LibraryView::Disc)
			{
				if (disc_copy.Active())
				{
					items = {disc_copy_item};
					Publish(items, view);
					status = disc_copy.ProgressText();
				}
				else if (!disc_probe.active) probe_disc(false);
				else status = "Checking physical DVD...";
			}
			else if ((view == LibraryView::Library || view == LibraryView::Network) && !network_requested)
			{
				network_requested = true;
				struct stat config{};
				if (stat(PS4Smb::ConfigFile, &config) == 0 && s_network_scan.Start())
					status = "Reading the network share...";
				else
					s_launcher.library_complete = true;
			}
			else if (view == LibraryView::Settings && !PS4Settings::IsOpen())
			{
				// (AI-assisted) The settings panel opens as soon as the page is chosen; Circle goes back
				// to the sidebar and L1/R1 to the neighbouring page.
				PS4Settings::OpenGlobal();
			}
		};
		// (AI-assisted) L1/R1: previous/next page from anywhere in the menu, landing in its content.
		const auto cycle_view = [&](bool forward) {
			if (s_theme != PS4Theme::Id::Classic)
			{
				const auto next = static_cast<LibraryView>(PS4Theme::StepPage(s_theme, static_cast<PS4Theme::Page>(view), forward ? 1 : -1));
				if (next != view)
					set_view(next);
				sidebar_focused = false;
				return;
			}
			const unsigned current = static_cast<unsigned>(view);
			set_view(static_cast<LibraryView>(forward ? (current + 1) % ViewCount : (current + ViewCount - 1) % ViewCount));
			sidebar_focused = false;
		};
		// After the settings panel closes: a changed cover style reloads the library's covers.
		const auto settings_closed = [&]() {
			const bool three_d = ReadCoverStyle3D();
			// (AI-assisted) Classic keeps every cover in memory, the themes only the ones on screen.
			const bool by_path = s_theme != PS4Theme::Id::Classic;
			LoadPlayerData();
			if (three_d != s_cover_style_3d || by_path != s_covers_by_path)
			{
				s_cover_style_3d = three_d;
				s_covers_by_path = by_path;
				ProbeLog("Game menu: cover style %s\n", three_d ? "3D" : "flat");
				library = Scan();
				append_network_games();
				if (network_games.empty())
					seed_recent_network_games();
				library_cover_index = 0;
				pump_library_cover();
			}
		};
		// (AI-assisted) Settings > Theme: the new look takes over with the next frame.
		const auto apply_theme = [&]() {
			const PS4Theme::Id next = ReadTheme();
			if (next == s_theme)
				return;
			s_theme = next;
			ProbeLog("Game menu: theme %s\n", PS4Theme::Name(next));
			sidebar_focused = false;
			s_launcher.settings_inside = true; // Crossbar: still changing this value
			Publish(items, view);
		};
		// (AI-assisted) Themes: shows the save states of the chosen game. False when it has none.
		const auto open_slots = [&]() {
			const Item& item = items[selected];
			unsigned newest = 0;
			for (unsigned i = 0; i < SaveStateSlots; i++)
			{
				s_launcher.slots[i].clear();
				s_launcher.slot_pictures[i].clear();
			}
			const auto states = s_saved_states.find(item.serial);
			if (!item.path.empty() && !item.serial.empty() && item.platform != GamePlatform::PS1 && states != s_saved_states.end())
			{
				for (const SavedState& state : states->second) // newest first
				{
					if ((item.crc != 0 && state.crc != item.crc) || !s_launcher.slots[state.slot - 1].empty())
						continue;
					s_launcher.slots[state.slot - 1] = PS4SaveStates::TimeAgo(state.when);
					s_launcher.slot_pictures[state.slot - 1] = PS4SaveStates::SlotPicture({item.serial, state.crc}, state.slot);
					if (newest == 0)
						newest = state.slot;
				}
			}
			s_launcher.slot_choice = newest;
			slots_path = item.path;
			return newest != 0;
		};
		// (AI-assisted) Themes: one step when a direction is pressed, then faster the longer it is held.
		const auto repeat = [&](u32 navigation, double now) {
			const bool fresh = navigation != held_direction;
			if (fresh)
				held_since = now;
			held_direction = navigation;
			if (navigation == 0 || (!fresh && now < next_repeat))
				return false;
			next_repeat = now + (fresh ? 0.35 : now - held_since > 1.6 ? 0.05 : 0.10);
			return true;
		};
		// Library refreshes now begin a serialized cover queue. The UI remains
		// responsive while each native HTTPS request completes in its own thread.
		pump_library_cover();
		{
			// (AI-assisted) Back on the page the last game was started from, on that game.
			unsigned saved_view = 0;
			char saved_path[1024] = {};
			if (FILE* file = std::fopen(LaunchPageFile, "rb"))
			{
				if (std::fscanf(file, "%u\n", &saved_view) == 1 && std::fgets(saved_path, sizeof(saved_path), file))
					saved_path[std::strcspn(saved_path, "\r\n")] = '\0';
				std::fclose(file);
				ProbeLog("Game menu: returning to page %u (%s)\n", saved_view, saved_path);
			}
			if ((s_theme == PS4Theme::Id::Classic ? saved_view < ViewCount : saved_view < PS4Theme::PageCount &&
					PS4Theme::HasPage(s_theme, static_cast<PS4Theme::Page>(saved_view))) &&
				static_cast<LibraryView>(saved_view) != LibraryView::Settings && static_cast<LibraryView>(saved_view) != view)
				set_view(static_cast<LibraryView>(saved_view));
			if (saved_path[0] != '\0')
			{
				const auto found = std::find_if(items.begin(), items.end(), [&](const Item& item) { return item.path == saved_path; });
				if (found != items.end())
				{
					selected = static_cast<size_t>(found - items.begin());
					Publish(items, view);
				}
			}
		}
		for (;;)
		{
			const bool themed = s_theme != PS4Theme::Id::Classic;
			Common::Timer frame_timer;
			// (AI-assisted) The themes move: a frame waits for the screen by itself, so only rest briefly.
			const auto rest = [&]() {
				Threading::Sleep(themed ? std::clamp(12 - static_cast<int>(frame_timer.GetTimeMilliseconds()), 1, 12) : 16);
			};
			// (AI-assisted) RetroAchievements: finish the token login while the menu is open (shows the
			// login notification here instead of only after a game starts). Nothing happens when it is off.
			Achievements::IdleUpdate();
			const double now = timer.GetTimeSeconds();
			if (s_network_scan.Collect())
			{
				const PS4Smb::ScanResult& network = s_network_scan.result;
				s_launcher.library_complete = true;
				if (network.enabled)
				{
					network_games = network.games;
					if (network.error.empty())
					{
						// (AI-assisted) From now on the themes may fetch backgrounds and screenshots there too.
						PS4MenuArt::AllowShare(true);
						MTGS::RunOnGSThread([]() { PS4Theme::RetryMissingArt(); });
					}
					network_status = network.error.empty() ?
					                     "Network: " + std::to_string(network_games.size()) + " game(s) on " + network.location :
					                     "Network " + network.location + ": " + network.error;
					const std::string old_path = items.empty() ? std::string() : items[selected].path;
					append_network_games();
					if (network_games.empty())
						seed_recent_network_games(); // keep recent network games when the share is unreachable
					library_cover_index = 0;
					items = BuildView(library, view, favorites, recent);
					const auto old_item = std::find_if(items.begin(), items.end(), [&](const Item& item) { return item.path == old_path; });
					selected = old_item == items.end() ? std::min(selected, items.size() - 1) : static_cast<size_t>(old_item - items.begin());
					Publish(items, view);
					pump_library_cover();
					if ((view == LibraryView::Library || view == LibraryView::Network) && (status.empty() || status == "Reading the network share..."))
						status = network_status;
					ProbeLog("Game menu: %s\n", network_status.c_str());
				}
				else if (status == "Reading the network share...")
					status.clear(); // switched off in smb.ini
			}
			if (library_cover.Collect())
			{
				for (Item& item : library)
				{
					if (item.serial == library_cover.Serial() && (!item.cover || (s_cover_style_3d && !IsCover3D(item.cover))))
					{
						if (auto cover = LoadCover(item.name + ".iso"))
							item.cover = std::move(cover);
					}
				}
				items = BuildView(library, view, favorites, recent);
				Publish(items, view);
				pump_library_cover();
			}
			if (disc_cover.Collect() && view == LibraryView::Disc && !disc_probe.active && disc_probe.reader &&
				disc_probe.reader->GetInfo().serial == disc_cover.Serial() && items.size() == 1 && items[0].path == PS4Disc::DevicePath)
			{
				if (disc_cover.Succeeded())
				{
					items[0].cover = LoadCover(disc_cover.Serial() + ".iso");
					Publish(items, view);
				}
				status = disc_status;
				if (!disc_cover.Succeeded())
					status += " Cover unavailable. Triangle to retry.";
			}
			if (disc_probe.Collect() && view == LibraryView::Disc)
			{
				if (disc_probe.reader)
				{
					const auto& disc = disc_probe.reader->GetInfo();
					const auto* game = GameDatabase::findGame(disc.serial);
					const std::string title = game ? std::string(game->name) : "PS2 DVD - " + disc.serial;
					// Serial identifies the exact disc edition; the database title is a fallback.
					auto cover = LoadCover(disc.serial + ".iso");
					if (!cover && game && title.find_first_of("/\\") == std::string::npos)
						cover = LoadCover(title + ".iso");
					if ((!cover || (s_cover_style_3d && !IsCover3D(cover))) && !boot_disc_when_ready && !disc_cover.Active())
						disc_cover.Start(disc.serial, {}, GamePlatform::PS2, s_cover_style_3d);
					items = {{title, PS4Disc::DevicePath, std::move(cover), false}};
					items[0].serial = disc.serial;
					items[0].platform = GamePlatform::PS2;
					items[0].size = static_cast<u64>(disc.sectors) * 2048;
					status = themed ? "" : disc.serial + (disc.dual_type ? " | Dual-layer DVD | Press X to start." : " | DVD | Press X to start.");
					if (boot_disc_when_ready && !boot_disc_serial.empty() && disc.serial != boot_disc_serial)
					{
						// (AI-assisted) Started from Recent/Favorites, but another disc is in the drive.
						status = "Insert " + boot_disc_title + " (" + boot_disc_serial + ") and press Cross again. In the drive: " + title + ".";
						disc_status = status;
						boot_disc_when_ready = false;
						boot_disc_serial.clear();
					}
					if (boot_disc_when_ready)
					{
						path = PS4Disc::DevicePath;
						platform = GamePlatform::PS2;
						s_selected_serial = disc.serial;
						// (AI-assisted) Physical discs show in Recent (and can be favorites from there).
						const std::string entry = MakeDiscEntry(disc.serial, title);
						recent.erase(std::remove_if(recent.begin(), recent.end(), [&](const std::string& p) {
							if (!IsDiscEntry(p))
								return false;
							std::string serial, name;
							SplitDiscEntry(p, serial, name);
							return serial == disc.serial;
						}), recent.end());
						recent.insert(recent.begin(), entry);
						if (recent.size() > 24)
							recent.resize(24);
						SavePathList(RecentFile, recent);
						if (launch_path.empty())
							launch_path = entry;
						PS4Disc::Prepare(std::move(disc_probe.reader));
						start = true;
						ProbeLog("Game menu: selected physical DVD %s\n", title.c_str());
						break;
					}
				}
				else
				{
					items = {{"Physical DVD unavailable", {}, {}, false}};
					status = disc_probe.error;
				}
				boot_disc_when_ready = false;
				disc_status = status;
				if (disc_cover.Active())
					status += " Downloading cover...";
				selected = 0;
				Publish(items, view);
			}
			if (disc_copy.Active() && now >= next_copy_text)
			{
				next_copy_text = now + 0.5;
				s_disc_copy_permille.store(disc_copy.Permille(), std::memory_order_relaxed);
				if (view == LibraryView::Disc)
					status = disc_copy.ProgressText();
			}
			if (disc_copy.Collect())
			{
				s_disc_copy_active.store(false, std::memory_order_relaxed);
				status = disc_copy.Message();
				if (disc_copy.Succeeded())
				{
					// Check the new image the way the library reads it, then show it in the library.
					std::string copied_serial;
					u32 copied_crc = 0;
					const bool readable = GameList::ReadDiscSerialAndCRC(disc_copy.Path(), &copied_serial, &copied_crc);
					status += readable && copied_serial == disc_copy.Serial() ? " Checked: " + copied_serial + "." :
					          readable ? " Check: the ISO reports serial " + copied_serial + "." :
					                     " Check: the ISO could not be read back.";
					ProbeLog("Disc copy: check %s serial=%s crc=%08X\n", readable ? "read" : "FAILED", copied_serial.c_str(), copied_crc);
					library = Scan();
					append_network_games();
					if (network_games.empty())
						seed_recent_network_games();
					library_cover_index = 0;
					pump_library_cover();
				}
				disc_status = status;
				if (view == LibraryView::Disc)
				{
					// Keep the result on screen; X re-reads the disc before starting it, Triangle refreshes.
					items = {disc_copy_item};
					selected = 0;
					Publish(items, view);
				}
				else
				{
					items = BuildView(library, view, favorites, recent);
					selected = std::min(selected, items.size() - 1);
					Publish(items, view);
				}
			}
			if (pad < 0 && now >= next_pad_open)
			{
				next_pad_open = now + 1.0;
				OrbisUserServiceUserId user = 0;
				if (sceUserServiceGetInitialUser(&user) == 0)
					pad = scePadOpen(user, 0, 0, nullptr);
			}
			OrbisPadData data{};
			const bool connected = PS4Remote::ReadPad(pad, &data) == 0 && data.connected;
			const u32 buttons = connected ? data.buttons : 0;
			u32 pressed = buttons & ~previous;
			previous = buttons;
			ServiceRemoteScreenshot();
			if (std::string remote_path; PS4Remote::TakeLaunch(&remote_path))
			{
				// (AI-assisted) Remote test link: start this game as Cross would, without adding it to Recent.
				Item item;
				const auto known = std::find_if(library.begin(), library.end(), [&](const Item& entry) { return entry.path == remote_path; });
				if (known != library.end())
					item = *known;
				else
				{
					item.path = remote_path;
					item.name = remote_path.substr(remote_path.find_last_of('/') + 1);
					if (PS4Smb::IsSmbPath(remote_path))
					{
						const PS4Smb::Game game = PS4Smb::GameFromPath(remote_path);
						item.name = game.title;
						item.serial = game.serial;
						item.platform = GamePlatform::PS2;
						item.network = true;
					}
				}
				InputIsoFile image;
				Error image_error;
				if (PS4Settings::IsOpen() || disc_copy.Active())
					PS4Remote::Reply("error launch: %s", PS4Settings::IsOpen() ? "the settings page is open" : "a disc is being copied");
				else if (!image.Open(remote_path, &image_error))
					PS4Remote::Reply("error launch: %s", image_error.GetDescription().c_str());
				else
				{
					image.Close();
					if (!PS4Smb::IsSmbPath(remote_path) && item.serial.empty())
						ReadImageInfo(item);
					path = launch_path = remote_path;
					launch_view = view;
					platform = item.platform;
					s_selected_serial = item.serial;
					continue_wanted = false;
					start_slot = 0;
					start = remote_start = true;
					ProbeLog("Game menu: selected %s (remote, serial=%s)\n", path.c_str(), item.serial.c_str());
					PS4Remote::SetState(PS4Remote::State::Loading);
					PS4Remote::Reply("ok launch %s", item.serial.empty() ? "?" : item.serial.c_str());
					remote_item = std::move(item);
					break;
				}
			}
			bool start_over = false; // (AI-assisted) start this game from the beginning ...
			unsigned from_slot = 0;  // ... or from this save state
			if (themed && PS4Settings::IsOpen())
			{
				// (AI-assisted) A settings page in a theme. Crossbar's own page has two levels: the row of
				// categories stays reachable with Left/Right until Cross opens the chosen setting.
				const bool game_page = PS4Settings::IsGameOpen();
				const bool categories = s_theme == PS4Theme::Id::Crossbar && !game_page && !s_launcher.settings_inside;
				const u32 navigation = ReadNavigation(data, connected);
				const bool step = repeat(navigation, now);
				int page_step = 0;
				if (!game_page && (pressed & (ORBIS_PAD_BUTTON_L1 | ORBIS_PAD_BUTTON_R1)))
					page_step = pressed & ORBIS_PAD_BUTTON_R1 ? 1 : -1;
				else if (categories && step && (navigation == ORBIS_PAD_BUTTON_LEFT || navigation == ORBIS_PAD_BUTTON_RIGHT))
					page_step = navigation == ORBIS_PAD_BUTTON_RIGHT ? 1 : -1;
				const LibraryView home = static_cast<LibraryView>(PS4Theme::Home(s_theme));
				if (page_step != 0)
				{
					const auto next = static_cast<LibraryView>(PS4Theme::StepPage(s_theme, PS4Theme::Page::Settings, page_step));
					if (next != LibraryView::Settings)
					{
						PS4Settings::Close();
						settings_closed();
						set_view(next);
					}
				}
				else if ((pressed & ORBIS_PAD_BUTTON_CIRCLE) && s_theme == PS4Theme::Id::Crossbar && !game_page && !categories)
					s_launcher.settings_inside = false;
				else if (pressed & ORBIS_PAD_BUTTON_CIRCLE)
				{
					PS4Settings::Close();
					settings_closed();
					if (!game_page)
						set_view(home);
					else if (view == LibraryView::Disc && !disc_probe.reader && !disc_probe.active)
						probe_disc(false); // reading the disc's settings used up the probed reader
					else if (view != LibraryView::Disc)
					{
						const std::string old_path = items[selected].path;
						items = BuildView(library, view, favorites, recent);
						const auto old_item = std::find_if(items.begin(), items.end(), [&](const Item& item) { return item.path == old_path; });
						selected = old_item == items.end() ? 0 : static_cast<size_t>(old_item - items.begin());
						Publish(items, view);
					}
				}
				else if (categories && (pressed & ORBIS_PAD_BUTTON_CROSS) && !PS4Settings::IsActionSelected())
					s_launcher.settings_inside = true;
				else if (s_theme == PS4Theme::Id::Crossbar && !game_page && !categories && (pressed & ORBIS_PAD_BUTTON_CROSS))
					s_launcher.settings_inside = false;
				else if (!(categories && (pressed & ORBIS_PAD_BUTTON_SQUARE)) && HandleThemeSettingsButtons(pressed))
					apply_theme();
				else if (step)
				{
					PS4Settings::HandleInput(navigation == ORBIS_PAD_BUTTON_UP   ? PS4Settings::Input::Up :
					                         navigation == ORBIS_PAD_BUTTON_DOWN ? PS4Settings::Input::Down :
					                         navigation == ORBIS_PAD_BUTTON_LEFT ? PS4Settings::Input::Left :
					                                                               PS4Settings::Input::Right);
					apply_theme();
				}
				from_slot = PS4Settings::TakeStartSlot();
				if (from_slot == 0)
				{
					Present(selected, status, connected, false, false, false);
					rest();
					continue;
				}
				PS4Settings::Close();
				settings_closed();
			}
			if (PS4Settings::IsOpen())
			{
				// (AI-assisted) Global settings page: all input goes to the panel until Circle.
				u32 settings_navigation = 0;
				if ((buttons & ORBIS_PAD_BUTTON_UP) || (connected && data.leftStick.y < 72))
					settings_navigation = ORBIS_PAD_BUTTON_UP;
				else if ((buttons & ORBIS_PAD_BUTTON_DOWN) || (connected && data.leftStick.y > 184))
					settings_navigation = ORBIS_PAD_BUTTON_DOWN;
				else if ((buttons & ORBIS_PAD_BUTTON_LEFT) || (connected && data.leftStick.x < 72))
					settings_navigation = ORBIS_PAD_BUTTON_LEFT;
				else if ((buttons & ORBIS_PAD_BUTTON_RIGHT) || (connected && data.leftStick.x > 184))
					settings_navigation = ORBIS_PAD_BUTTON_RIGHT;
				if (pressed & (ORBIS_PAD_BUTTON_L1 | ORBIS_PAD_BUTTON_R1))
				{
					PS4Settings::Close();
					settings_closed();
					cycle_view((pressed & ORBIS_PAD_BUTTON_R1) != 0);
					held_direction = 0;
					Present(selected, status, connected, sidebar_focused, false, false);
					Threading::Sleep(16);
					continue;
				}
				if (pressed & ORBIS_PAD_BUTTON_CIRCLE)
				{
					const bool game_page = PS4Settings::IsGameOpen();
					PS4Settings::HandleInput(PS4Settings::Input::Cancel);
					settings_closed();
					// (AI-assisted) A game's settings go back to the game list, the global ones to the sidebar.
					sidebar_focused = !game_page;
					status = game_page ? "Changes for " + items[selected].name + " apply when it starts." :
					                     "Settings saved. They apply when a game starts.";
					if (game_page && view == LibraryView::Disc && !disc_probe.reader && !disc_probe.active)
					{
						const std::string result = status;
						probe_disc(false); // the settings page used up the probed reader
						status = disc_status = result;
					}
				}
				else if (pressed & ORBIS_PAD_BUTTON_CROSS)
					PS4Settings::HandleInput(PS4Settings::Input::Confirm);
				else if (pressed & ORBIS_PAD_BUTTON_SQUARE)
					PS4Settings::HandleInput(PS4Settings::Input::Reset);
				else if (settings_navigation && (settings_navigation != held_direction || now >= next_repeat))
				{
					PS4Settings::HandleInput(settings_navigation == ORBIS_PAD_BUTTON_UP   ? PS4Settings::Input::Up :
					                         settings_navigation == ORBIS_PAD_BUTTON_DOWN ? PS4Settings::Input::Down :
					                         settings_navigation == ORBIS_PAD_BUTTON_LEFT ? PS4Settings::Input::Left :
					                                                                        PS4Settings::Input::Right);
					next_repeat = now + (settings_navigation == held_direction ? 0.10 : 0.35);
				}
				held_direction = settings_navigation;
				apply_theme();
				from_slot = PS4Settings::TakeStartSlot();
				if (from_slot == 0)
				{
					Present(selected, status, connected, sidebar_focused, false, false);
					Threading::Sleep(16);
					continue;
				}
				PS4Settings::Close();
				settings_closed();
			}
			if (exit_dialog_visible)
			{
				u32 dialog_navigation = 0;
				if (buttons & ORBIS_PAD_BUTTON_LEFT)
					dialog_navigation = ORBIS_PAD_BUTTON_LEFT;
				else if (buttons & ORBIS_PAD_BUTTON_RIGHT)
					dialog_navigation = ORBIS_PAD_BUTTON_RIGHT;
				else if (connected && data.leftStick.x < 72)
					dialog_navigation = ORBIS_PAD_BUTTON_LEFT;
				else if (connected && data.leftStick.x > 184)
					dialog_navigation = ORBIS_PAD_BUTTON_RIGHT;
				if (dialog_navigation && (dialog_navigation != held_direction || now >= next_repeat))
				{
					exit_confirm = dialog_navigation == ORBIS_PAD_BUTTON_LEFT;
					next_repeat = now + (dialog_navigation == held_direction ? 0.12 : 0.35);
				}
				held_direction = dialog_navigation;
				if (pressed & ORBIS_PAD_BUTTON_LEFT)
					exit_confirm = true;
				else if (pressed & ORBIS_PAD_BUTTON_RIGHT)
					exit_confirm = false;
				if (pressed & ORBIS_PAD_BUTTON_CIRCLE)
					exit_dialog_visible = false;
				else if (pressed & ORBIS_PAD_BUTTON_CROSS)
				{
					if (exit_confirm)
						break;
					exit_dialog_visible = false;
				}
				Present(selected, status, connected, sidebar_focused, exit_dialog_visible, exit_confirm);
				rest();
				continue;
			}
			if (s_launcher.slot_choice != 0 && from_slot == 0)
			{
				// (AI-assisted) Themes: the save states of a game are open. The list behind them may have changed.
				const auto shown = std::find_if(items.begin(), items.end(), [&](const Item& item) { return item.path == slots_path; });
				const u32 step = ReadNavigation(data, connected);
				const bool moved = repeat(step, now);
				if (!themed || shown == items.end() || (pressed & ORBIS_PAD_BUTTON_CIRCLE) || (moved && step == ORBIS_PAD_BUTTON_UP))
					s_launcher.slot_choice = 0;
				else
				{
					selected = static_cast<size_t>(shown - items.begin());
					if (moved && (step == ORBIS_PAD_BUTTON_LEFT || step == ORBIS_PAD_BUTTON_RIGHT))
					{
						const int direction = step == ORBIS_PAD_BUTTON_RIGHT ? 1 : -1;
						for (int next = static_cast<int>(s_launcher.slot_choice) + direction; next >= 1 && next <= static_cast<int>(SaveStateSlots); next += direction)
						{
							if (s_launcher.slots[next - 1].empty())
								continue;
							s_launcher.slot_choice = static_cast<unsigned>(next);
							break;
						}
					}
					if (pressed & ORBIS_PAD_BUTTON_TRIANGLE)
						start_over = true;
					else if (pressed & ORBIS_PAD_BUTTON_CROSS)
						from_slot = s_launcher.slot_choice;
				}
				if (!start_over && from_slot == 0)
				{
					Present(selected, status, connected, false, false, false);
					rest();
					continue;
				}
			}
			const bool start_chosen = start_over || from_slot != 0;
			if (start_chosen)
			{
				s_launcher.slot_choice = 0;
				pressed = ORBIS_PAD_BUTTON_CROSS; // goes on as Cross on this game does
			}
			if (themed && (pressed & ORBIS_PAD_BUTTON_CIRCLE) && view != static_cast<LibraryView>(PS4Theme::Home(s_theme)))
			{
				// (AI-assisted) Themes: Circle goes back to the first page, and from there out of the app.
				set_view(static_cast<LibraryView>(PS4Theme::Home(s_theme)));
				Present(selected, status, connected, false, false, false);
				rest();
				continue;
			}
			if (pressed & ORBIS_PAD_BUTTON_CIRCLE)
			{
				boot_disc_when_ready = false;
				exit_dialog_visible = true;
				exit_confirm = false;
				Present(selected, status, connected, sidebar_focused, true, false);
				Threading::Sleep(16);
				continue;
			}
			if ((pressed & ORBIS_PAD_BUTTON_TRIANGLE) && view == LibraryView::Disc)
			{
				if (disc_copy.Active())
					status = "The disc is being copied. Square cancels the copy.";
				else
					probe_disc(false);
			}
			else if (view != LibraryView::Disc && (pressed & (themed ? ORBIS_PAD_BUTTON_TOUCH_PAD : ORBIS_PAD_BUTTON_TRIANGLE)))
			{
				const std::string old_path = items[selected].path;
				LoadPlayerData();
				library = Scan();
				append_network_games();
				if (network_games.empty())
					seed_recent_network_games();
				network_requested = true;
				struct stat config{};
				const bool network_scan = s_network_scan.Start() && themed && stat(PS4Smb::ConfigFile, &config) == 0;
				library_cover_index = 0;
				items = BuildView(library, view, favorites, recent);
				pump_library_cover();
				const auto old_item = std::find_if(items.begin(), items.end(), [&](const Item& item) { return item.path == old_path; });
				selected = old_item == items.end() ? 0 : static_cast<size_t>(old_item - items.begin());
				Publish(items, view);
				status = network_scan ? "Reading the network share..." : themed ? "The list is up to date." : "";
			}
			if (pressed & (ORBIS_PAD_BUTTON_L1 | ORBIS_PAD_BUTTON_R1))
			{
				cycle_view((pressed & ORBIS_PAD_BUTTON_R1) != 0);
				Present(selected, status, connected, sidebar_focused, false, false);
				Threading::Sleep(16);
				continue;
			}
			if (themed && !start_chosen)
			{
				const u32 step = ReadNavigation(data, connected);
				const bool busy = status.size() > 3 && status.compare(status.size() - 3, 3, "...") == 0;
				if (repeat(step, now))
				{
					const PS4Theme::Direction direction = step == ORBIS_PAD_BUTTON_UP   ? PS4Theme::Direction::Up :
					                                      step == ORBIS_PAD_BUTTON_DOWN ? PS4Theme::Direction::Down :
					                                      step == ORBIS_PAD_BUTTON_LEFT ? PS4Theme::Direction::Left :
					                                                                      PS4Theme::Direction::Right;
					if (direction == PS4Theme::Direction::Down && (s_theme == PS4Theme::Id::Stage || view == LibraryView::Disc))
					{
						// Nothing lies below a game here: its save states.
						if (!(view == LibraryView::Disc && disc_copy.Active()))
							open_slots();
					}
					else if (!PS4Theme::MoveInList(s_theme, direction, items.size(), selected))
						cycle_view(direction == PS4Theme::Direction::Right);
					else if (!busy)
						status.clear();
				}
				if ((pressed & (ORBIS_PAD_BUTTON_L2 | ORBIS_PAD_BUTTON_R2)) && !items[selected].path.empty() && view != LibraryView::Disc)
				{
					selected = PS4Theme::JumpLetter(items.size(), selected, pressed & ORBIS_PAD_BUTTON_R2 ? 1 : -1,
						[&](size_t index) -> const std::string& { return items[index].name; });
					s_launcher.letter_jumps++;
					if (!busy)
						status.clear();
				}
				if ((pressed & ORBIS_PAD_BUTTON_TRIANGLE) && view != LibraryView::Disc && !items[selected].path.empty())
				{
					status = open_slots() ? "" : "This game has no save states yet. Cross starts it.";
				}
				if (PS4Settings::IsOpen())
				{
					Present(selected, status, connected, false, false, false); // Left/Right reached Settings
					rest();
					continue;
				}
			}
			u32 navigation = 0;
			if (themed)
				navigation = 0; // done above
			else if (buttons & ORBIS_PAD_BUTTON_LEFT)
				navigation = ORBIS_PAD_BUTTON_LEFT;
			else if (buttons & ORBIS_PAD_BUTTON_RIGHT)
				navigation = ORBIS_PAD_BUTTON_RIGHT;
			else if (buttons & ORBIS_PAD_BUTTON_UP)
				navigation = ORBIS_PAD_BUTTON_UP;
			else if (buttons & ORBIS_PAD_BUTTON_DOWN)
				navigation = ORBIS_PAD_BUTTON_DOWN;
			if (connected && navigation == 0 && !themed)
			{
				if (data.leftStick.x < 72)
					navigation = ORBIS_PAD_BUTTON_LEFT;
				else if (data.leftStick.x > 184)
					navigation = ORBIS_PAD_BUTTON_RIGHT;
				else if (data.leftStick.y < 72)
					navigation = ORBIS_PAD_BUTTON_UP;
				else if (data.leftStick.y > 184)
					navigation = ORBIS_PAD_BUTTON_DOWN;
			}
			if (navigation && (navigation != held_direction || now >= next_repeat))
			{
				if (sidebar_focused)
				{
					unsigned next = static_cast<unsigned>(view);
					if (navigation == ORBIS_PAD_BUTTON_UP && next > 0)
						set_view(static_cast<LibraryView>(next - 1));
					else if (navigation == ORBIS_PAD_BUTTON_DOWN && next + 1 < ViewCount)
						set_view(static_cast<LibraryView>(next + 1));
					else if (navigation == ORBIS_PAD_BUTTON_RIGHT && view == LibraryView::Settings)
						PS4Settings::OpenGlobal();
					else if (navigation == ORBIS_PAD_BUTTON_RIGHT)
						sidebar_focused = false;
				}
				else
				{
					const size_t column = selected % GridColumns;
					const size_t row = selected / GridColumns;
					const size_t row_count = (items.size() + GridColumns - 1) / GridColumns;
					if (navigation == ORBIS_PAD_BUTTON_LEFT && column == 0)
						sidebar_focused = true;
					else if (navigation == ORBIS_PAD_BUTTON_LEFT)
						--selected;
					else if (navigation == ORBIS_PAD_BUTTON_RIGHT && column + 1 < GridColumns && selected + 1 < items.size())
						++selected;
					else if (navigation == ORBIS_PAD_BUTTON_UP && selected >= GridColumns)
						selected -= GridColumns;
					else if (navigation == ORBIS_PAD_BUTTON_DOWN && row + 1 < row_count)
						selected = std::min(selected + GridColumns, items.size() - 1);
				}
				next_repeat = now + (navigation == held_direction ? 0.10 : 0.35);
				status.clear();
			}
			if (!themed)
				held_direction = navigation;
			if ((pressed & ORBIS_PAD_BUTTON_SQUARE) && view == LibraryView::Disc)
			{
				if (disc_copy.Active())
				{
					disc_copy.Cancel();
					status = disc_copy.ProgressText();
					ProbeLog("Disc copy: cancel requested\n");
				}
				else if (disc_probe.active)
					status = "Wait until the disc has been read.";
				else if (!disc_probe.reader || items.empty() || items[0].path != PS4Disc::DevicePath)
					status = "No PS2 DVD detected. Insert one and press Triangle.";
				else
				{
					std::string error;
					disc_copy_item = items[0];
					if (disc_copy.Start(disc_probe.reader, items[0].name, error))
					{
						s_disc_copy_permille.store(0, std::memory_order_relaxed);
						s_disc_copy_active.store(true, std::memory_order_relaxed);
						status = disc_copy.ProgressText();
						next_copy_text = now + 0.5;
					}
					else
						status = error;
					disc_status = status;
				}
			}
			if ((pressed & ORBIS_PAD_BUTTON_OPTIONS) && view == LibraryView::Disc)
			{
				// (AI-assisted) Options: the disc's game settings, as on the other pages. The settings file is named
				// after the serial and the ELF CRC, read here through the disc source (the probed reader is used up;
				// the Disc page reads the drive again when the panel closes).
				if (disc_copy.Active())
					status = "The disc is being copied. Square cancels the copy first.";
				else if (disc_probe.active)
					status = "Wait until the disc has been read.";
				else if (!disc_probe.reader || items.empty() || items[0].path != PS4Disc::DevicePath)
					status = "No PS2 DVD detected. Insert one and press Triangle.";
				else
				{
					Present(selected, "Reading the disc...", connected, sidebar_focused, false, false);
					const std::string title = items[0].name;
					std::string serial = disc_probe.reader->GetInfo().serial;
					u32 crc = 0;
					PS4Disc::Prepare(std::move(disc_probe.reader));
					Error open_error;
					CDVD = &CDVDapi_Disc;
					if (CDVD->open(PS4Disc::DevicePath, &open_error))
					{
						std::string read_serial;
						DoCDVDdetectDiskType();
						cdvdGetDiscInfo(&read_serial, nullptr, nullptr, nullptr, &crc, nullptr);
						DoCDVDclose();
						if (!read_serial.empty())
							serial = read_serial;
					}
					ProbeLog("Game menu: disc game settings id serial=%s crc=%08X%s\n", serial.c_str(), crc,
						open_error.IsValid() ? (" (" + open_error.GetDescription() + ")").c_str() : "");
					if (crc != 0 && PS4Settings::OpenGameFor(serial, crc, title))
					{
						status.clear();
						sidebar_focused = false;
					}
					else
					{
						status = "Could not read this disc's serial and CRC (needed for its settings).";
						probe_disc(false);
					}
				}
			}
			if ((pressed & ORBIS_PAD_BUTTON_TOUCH_PAD) && view == LibraryView::Disc)
			{
				// (AI-assisted) Eject the DVD (touchpad; Options opens the disc's game settings).
				if (disc_copy.Active())
					status = "The disc is being copied. Square cancels the copy first.";
				else if (disc_probe.active)
					status = "Wait until the disc has been read.";
				else
				{
					disc_probe.reader.reset();
					Present(selected, "Ejecting the disc...", connected, sidebar_focused, false, false);
					std::string error;
					if (PS4Disc::Eject(error))
					{
						items = {{"No disc", {}, {}, false}};
						selected = 0;
						Publish(items, view);
						status = "Disc ejected. Insert another one and press Triangle.";
					}
					else
						status = error;
					disc_status = status;
				}
			}
			if ((pressed & ORBIS_PAD_BUTTON_OPTIONS) && view != LibraryView::Disc && view != LibraryView::Settings && !sidebar_focused)
			{
				// (AI-assisted) Open the chosen game's settings page. The game file is named after the serial
				// and the ELF CRC; network games read them from the share now (local ones at the scan).
				Item& chosen = items[selected];
				if (chosen.path.empty())
					status = "No game is available in this view.";
				else if (chosen.platform == GamePlatform::PS1)
					status = "Game settings are for PS2 games.";
				else if (IsDiscEntry(chosen.path) && chosen.crc == 0)
				{
					// (AI-assisted) A disc in Recent/Favorites: its CRC comes from its settings file, if it has one.
					const std::string prefix = chosen.serial + "_";
					if (DIR* dir = opendir("/data/PS4SX2/gamesettings"))
					{
						while (const dirent* entry = readdir(dir))
						{
							const std::string name = entry->d_name;
							if (name.size() == prefix.size() + 12 && name.compare(0, prefix.size(), prefix) == 0)
								chosen.crc = static_cast<u32>(std::strtoul(name.substr(prefix.size(), 8).c_str(), nullptr, 16));
						}
						closedir(dir);
					}
					if (chosen.crc != 0 && PS4Settings::OpenGameFor(chosen.serial, chosen.crc, chosen.name))
						status.clear();
					else
						status = "Insert the disc and press Options on the Disc page for its settings.";
				}
				else
				{
					std::string serial = chosen.serial;
					u32 crc = chosen.crc;
					if (crc == 0)
					{
						Present(selected, chosen.network ? "Reading the game from the network share..." : "Reading the game...",
							connected, false, false, false);
						std::string read_serial;
						if (GameList::ReadDiscSerialAndCRC(chosen.path, &read_serial, &crc) && crc != 0)
						{
							if (!read_serial.empty())
								serial = read_serial;
							for (Item& entry : library)
							{
								if (entry.path == chosen.path)
								{
									entry.crc = crc;
									entry.serial = serial;
								}
							}
							chosen.crc = crc;
							chosen.serial = serial;
						}
						ProbeLog("Game menu: game settings id %s -> serial=%s crc=%08X\n", chosen.path.c_str(), serial.c_str(), crc);
					}
					if (crc == 0)
						status = "Could not read this game's serial and CRC (needed for its settings).";
					else if (PS4Settings::OpenGameFor(serial, crc, chosen.name))
						status.clear();
					else
						status = "Could not open the settings for this game.";
				}
				Present(selected, status, connected, false, false, false);
				Threading::Sleep(16);
				continue;
			}
			if ((pressed & ORBIS_PAD_BUTTON_SQUARE) && !sidebar_focused && view != LibraryView::Disc)
			{
				const std::string selected_path = items[selected].path;
				if (!selected_path.empty())
				{
					const auto found = std::find(favorites.begin(), favorites.end(), selected_path);
					const bool removing = found != favorites.end();
					if (removing)
						favorites.erase(found);
					else
						favorites.push_back(selected_path);
					status = SavePathList(FavoritesFile, favorites) ?
					             (removing ? "Removed from favorites." : "Added to favorites.") :
					             "Could not save favorites.";
					items = BuildView(library, view, favorites, recent);
					const auto same_item = std::find_if(items.begin(), items.end(), [&](const Item& item) { return item.path == selected_path; });
					selected = same_item == items.end() ? std::min(selected, items.size() - 1) : static_cast<size_t>(same_item - items.begin());
					Publish(items, view);
				}
			}
			if ((pressed & ORBIS_PAD_BUTTON_CROSS) && view == LibraryView::Settings)
			{
				PS4Settings::OpenGlobal();
				Present(selected, status, connected, sidebar_focused, false, false);
				Threading::Sleep(16);
				continue;
			}
			if (pressed & ORBIS_PAD_BUTTON_CROSS)
			{
				if (sidebar_focused)
				{
					sidebar_focused = false;
					continue;
				}
				if (disc_copy.Active())
				{
					// (AI-assisted) The copy holds the drive and the storage; a game would compete with it.
					status = "A disc is being copied (Disc page). Wait for it, or cancel it there with Square.";
					Present(selected, status, connected, false, false, false);
					Threading::Sleep(16);
					continue;
				}
				launch_view = view;
				launch_path = items[selected].path;
				continue_wanted = themed && !start_chosen && view != LibraryView::Disc;
				start_slot = from_slot;
				if (IsDiscEntry(items[selected].path))
				{
					// (AI-assisted) A disc from Recent/Favorites: read the drive on the Disc page and start it if it is
					// that disc. The menu comes back to this page after the game.
					SplitDiscEntry(items[selected].path, boot_disc_serial, boot_disc_title);
					set_view(LibraryView::Disc);
					if (disc_probe.active)
						boot_disc_when_ready = true;
					else
						probe_disc(true);
					status = "Reading the drive for " + boot_disc_title + "...";
					Present(selected, status, connected, false, false, false);
					Threading::Sleep(16);
					continue;
				}
				if (view == LibraryView::Disc)
				{
					// Re-probe before launch, so an ejected/replaced DVD cannot use old metadata.
					boot_disc_serial.clear();
					launch_path.clear();
					probe_disc(true);
					Present(selected, status, connected, false, false, false);
					Threading::Sleep(16);
					continue;
				}
				path = items[selected].path;
				struct stat info{};
				if (path.empty())
					status = view == LibraryView::Disc     ? "Physical disc support is being prepared." :
					         view == LibraryView::Settings ? "Press X to open the settings." :
					                                         "No game is available in this view.";
				else if (!PS4Smb::IsSmbPath(path) && (stat(path.c_str(), &info) != 0 || !S_ISREG(info.st_mode) || info.st_size <= 0))
					status = themed ? "This file is gone. The touchpad looks for games again." : "File unavailable. Press Triangle to refresh the library.";
				else
				{
					// (AI-assisted) Keep an unreadable/unsupported image in the launcher
					// with an error, instead of tearing down the UI and exiting the app.
					if (PS4Smb::IsSmbPath(path))
						Present(selected, "Connecting to the network share...", connected, false, false, false);
					InputIsoFile image;
					Error image_error;
					if (!image.Open(path, &image_error))
					{
						status = "Cannot open game: " + image_error.GetDescription();
						ProbeLog("Game menu: launch rejected %s: %s\n", path.c_str(), image_error.GetDescription().c_str());
						Present(selected, status, connected, false, false, false);
						Threading::Sleep(16);
						continue;
					}
					image.Close();
					recent.erase(std::remove(recent.begin(), recent.end(), path), recent.end());
					recent.insert(recent.begin(), path);
					if (recent.size() > 24)
						recent.resize(24);
					if (!SavePathList(RecentFile, recent))
						ProbeLog("Game menu: could not save recent list\n");
					Present(selected, "Starting...", connected, false, false, false);
					// Consume the confirmation before handing the controller to the game.
					while (PS4Remote::ReadPad(pad, &data) == 0 && data.connected && (data.buttons & (ORBIS_PAD_BUTTON_CROSS | ORBIS_PAD_BUTTON_TRIANGLE)))
						Threading::Sleep(16);
					start = true;
					ProbeLog("Game menu: selected %s\n", path.c_str());
					platform = items[selected].platform;
					s_selected_serial = items[selected].serial;
					break;
				}
			}
			Present(selected, connected ? (view == LibraryView::Disc && status.empty() ? disc_status : status) : "Connect a controller to choose a game.", connected,
				sidebar_focused, false, false);
			rest();
		}
		if (start)
		{
			// (AI-assisted) For the loading screen, the pause menu and "last played".
			const Item& started = remote_start ? remote_item : items[std::min(selected, items.size() - 1)];
			if (!remote_start)
				SaveLastPlayed(started);
			s_launched = ToThemeGame(started);
			const auto& saves = s_launched.saves; // newest first
			const auto save = start_slot == 0 ? saves.begin() :
			                                    std::find_if(saves.begin(), saves.end(), [&](const PS4Theme::Slot& slot) { return slot.number == start_slot; });
			if ((continue_wanted || start_slot != 0) && platform != GamePlatform::PS1 && save != saves.end())
			{
				s_continue_slot = save->number;
				s_continue_text = "Loading slot " + std::to_string(s_continue_slot) + ", saved " + save->when;
				ProbeLog("Game menu: will continue from save state slot %u%s\n", s_continue_slot, start_slot != 0 ? " (chosen)" : "");
			}
			else if (start_slot != 0)
				ProbeLog("Game menu: save state slot %u is not of this game, it starts from the beginning\n", start_slot);
			// (AI-assisted) Remember where this game was started (see LaunchPageFile).
			if (FILE* file = std::fopen(LaunchPageFile, "wb"))
			{
				std::fprintf(file, "%u\n%s\n", static_cast<unsigned>(launch_view), launch_path.c_str());
				std::fclose(file);
			}
		}
		// (AI-assisted) Leaving the menu stops a running disc copy (its part file is removed).
		if (disc_copy.Active())
		{
			disc_copy.Cancel();
			while (!disc_copy.Collect())
			{
				Present(selected, "Stopping the disc copy...", true, sidebar_focused, false, false);
				Threading::Sleep(16);
			}
			s_disc_copy_active.store(false, std::memory_order_relaxed);
		}
		PS4Remote::SetState(start ? PS4Remote::State::Loading : PS4Remote::State::Closing);
		// Never destroy a live probe or leave a detached thread using menu state.
		disc_cover.Cancel();
		while (disc_cover.Active() && !disc_cover.Collect())
		{
			Present(selected, "Finishing cover request...", true, sidebar_focused, false, false);
			Threading::Sleep(16);
		}
		// The driver timeout is requested per command; hardware behavior needs proper testing.
		while (disc_probe.active && !disc_probe.Collect())
		{
			Present(selected, "Finishing disc detection...", true, sidebar_focused, false, false);
			Threading::Sleep(16);
		}
		if (start && path == PS4Disc::DevicePath)
		{
			OrbisPadData released{};
			while (PS4Remote::ReadPad(pad, &released) == 0 && released.connected && (released.buttons & ORBIS_PAD_BUTTON_CROSS))
				Threading::Sleep(16);
		}
		MTGS::RunOnGSThread([start, game = s_launched]() {
			s_gs_loading.game = game;
			s_gs_launcher = {};
			if (!start)
				PS4Theme::ReleaseArt();
			s_visible = false;
			s_sidebar_focused = false;
			s_exit_dialog_visible = false;
			s_exit_confirm = false;
			s_items.clear();
			s_status.clear();
			s_loading_visible = start;
			s_loading_carousel = false;
			s_loading_progress = start ? 10u : 0u;
			s_loading_status = start ? "Preparing emulator..." : "";
			ClearCoverTextures();
			if (start)
				GSPresentCurrentFrame();
		});
		MTGS::WaitGS(false);
		return start;
	}

	namespace
	{
		// (AI-assisted) GS thread: the themes' clock, one step for each frame.
		void StepThemeTime()
		{
			static Common::Timer s_theme_timer;
			if (!s_gs_time_set)
				PS4Theme::SetTime(s_theme_timer.GetTimeSeconds());
			s_gs_time_set = true;
		}

		bool RenderTheme()
		{
			const bool paused = UnpackInGameMenuState(s_in_game_state.load(std::memory_order_acquire)).visible;
			if (s_loading_visible)
			{
				StepThemeTime();
				s_gs_loading.theme = s_gs_theme;
				s_gs_loading.status = s_loading_status;
				s_gs_loading.progress = s_loading_progress;
				s_gs_loading.bar = s_loading_bar;
				PS4Theme::DrawLoading(s_gs_loading);
			}
			else if (s_visible)
			{
				StepThemeTime();
				PS4Theme::DrawLauncher(s_gs_launcher);
			}
			else if (const auto settings = PS4Settings::ThemeView())
			{
				StepThemeTime();
				PS4Theme::DrawPausedSettings(s_gs_theme, s_gs_pause, *settings);
			}
			else if (paused)
			{
				StepThemeTime();
				PS4Theme::DrawPause(s_gs_pause);
			}
			else
				return false;
			s_gs_time_set = false;
			s_gs_animating.store(PS4Theme::Animating(), std::memory_order_relaxed);
			return true;
		}
	} // namespace

	bool Themed() { return s_theme != PS4Theme::Id::Classic; }
	bool ThemeOnScreen() { return s_gs_theme != PS4Theme::Id::Classic; }
	float NotificationTop()
	{
		if (s_loading_visible || s_intro_visible)
			return -1.0f;
		if (!s_visible)
			return 98.0f; // below the performance bar
		// Below the menu's clock; Index has the game's title there, so in that theme over its screenshots.
		return s_gs_theme == PS4Theme::Id::Index ? 752.0f : 130.0f;
	}

	bool PlacePausedGame(float rect[4])
	{
		if (s_gs_theme == PS4Theme::Id::Classic || s_visible || s_loading_visible ||
			!UnpackInGameMenuState(s_in_game_state.load(std::memory_order_acquire)).visible || PS4Settings::ThemeView())
			return false;
		StepThemeTime();
		return PS4Theme::PlacePausedGame(s_gs_theme, rect);
	}

	unsigned StepInGameRow(unsigned row, int direction) { return PS4Theme::StepPauseRow(s_theme, row, direction); }

	bool HandleThemeSettingsButtons(u32 pressed)
	{
		if (pressed & ORBIS_PAD_BUTTON_CROSS)
			PS4Settings::HandleInput(PS4Settings::Input::Next);
		else if (pressed & ORBIS_PAD_BUTTON_SQUARE)
			PS4Settings::HandleInput(PS4Settings::Input::Reset);
		else if (pressed & ORBIS_PAD_BUTTON_L2)
			PS4Settings::HandleInput(PS4Settings::Input::PreviousGroup);
		else if (pressed & ORBIS_PAD_BUTTON_R2)
			PS4Settings::HandleInput(PS4Settings::Input::NextGroup);
		else
			return false;
		return true;
	}

	void RedrawInGame()
	{
		if (!s_gs_animating.load(std::memory_order_relaxed) || (!s_in_game_shown && (s_theme == PS4Theme::Id::Classic || !PS4Settings::IsOpen())))
			return;
		MTGS::RunOnGSThread([]() { GSPresentCurrentFrame(); });
		MTGS::WaitGS(false);
	}

	void SetInGameSlots(std::array<std::string, 5> when, std::array<std::string, 5> pictures)
	{
		s_in_game_slots = std::move(when);
		s_in_game_slot_pictures = std::move(pictures);
	}

	bool Render()
	{
		// (AI-assisted) The start-up animation and Classic are drawn below.
		if (s_gs_theme != PS4Theme::Id::Classic && !s_intro_visible && !(s_loading_visible && s_loading_carousel))
			return RenderTheme();
		if (s_intro_visible)
		{
			ImDrawList* draw = ImGui::GetBackgroundDrawList();
			const ImVec2 size = ImGui::GetIO().DisplaySize;
			draw->AddRectFilled(ImVec2(0, 0), size, IM_COL32(0, 0, 0, 255));
			if (ImTextureData* frame = GetIntroTexture())
			{
				const float scale = std::min(size.x / static_cast<float>(frame->Width), size.y / static_cast<float>(frame->Height));
				const ImVec2 frame_size(frame->Width * scale, frame->Height * scale);
				const ImVec2 origin((size.x - frame_size.x) * 0.5f, (size.y - frame_size.y) * 0.5f);
				draw->AddImage(frame->GetTexRef(), origin, ImVec2(origin.x + frame_size.x, origin.y + frame_size.y));
			}
			return true;
		}
		if (s_loading_visible)
		{
			ImDrawList* draw = ImGui::GetBackgroundDrawList();
			ImFont* font = ImGui::GetFont();
			const ImVec2 size = ImGui::GetIO().DisplaySize;
			const float scale = std::min(size.x / 1920.0f, size.y / 1080.0f);
			const ImVec2 origin((size.x - 1920.0f * scale) * 0.5f, (size.y - 1080.0f * scale) * 0.5f);
			const auto point = [&](float x, float y) { return ImVec2(origin.x + x * scale, origin.y + y * scale); };
			draw->AddRectFilled(ImVec2(0, 0), size, IM_COL32(2, 7, 15, 255));
			if (ImTextureData* background = GetCoverTexture(FindUiAsset("loading_background")))
				draw->AddImage(background->GetTexRef(), point(0, 0), point(1920, 1080));
			if (s_loading_carousel)
			{
				constexpr float travel = 2380.0f;
				constexpr float spacing = 520.0f;
				constexpr float art_size = 220.0f;
				for (unsigned index = 0; index < 4; index++)
				{
					const float x = std::fmod(s_loading_carousel_phase + static_cast<float>(index) * spacing, travel) - 230.0f;
					char name[32];
					std::snprintf(name, sizeof(name), "loading_carousel_%u", index + 1);
					if (ImTextureData* art = GetCoverTexture(FindUiAsset(name)))
						draw->AddImage(art->GetTexRef(), point(x, 830), point(x + art_size, 830 + art_size),
							ImVec2(0, 0), ImVec2(1, 1), IM_COL32(225, 240, 255, 235));
				}
			}

			// (AI-assisted) CyberTV-style loading bar: compact dark rail, neon glow,
			// blue/cyan fill, highlight and a real stage percentage. Needs proper testing
			// on a 720p console output in addition to the normal 1080p path.
			// Under the name in the start background (pic1.png) and as wide as the name.
			constexpr float bx = 144.0f, by = 660.0f, bw = 612.0f, bh = 14.0f;
			const float progress = static_cast<float>(std::min(s_loading_progress, 100u)) / 100.0f;
			const float fill_width = std::max(0.0f, (bw - 4.0f) * progress);
			if (s_loading_bar || s_loading_carousel)
			{
				for (int glow = 4; glow >= 1; --glow)
				{
					const float spread = static_cast<float>(glow) * 5.0f;
					draw->AddRectFilled(point(bx - spread, by - spread), point(bx + bw + spread, by + bh + spread),
						IM_COL32(0, 126, 255, 12 + (4 - glow) * 7), (7.0f + spread) * scale);
				}
				draw->AddRectFilled(point(bx, by), point(bx + bw, by + bh), IM_COL32(5, 18, 35, 245), 7.0f * scale);
				draw->AddRect(point(bx, by), point(bx + bw, by + bh), IM_COL32(49, 94, 143, 235), 7.0f * scale,
					1.0f * scale, 0);
				if (fill_width > 0.0f)
				{
					draw->AddRectFilledMultiColor(point(bx + 2, by + 2), point(bx + 2 + fill_width, by + bh - 2),
						IM_COL32(0, 88, 255, 255), IM_COL32(0, 220, 255, 255),
						IM_COL32(0, 178, 255, 255), IM_COL32(34, 126, 255, 255));
					if (fill_width > 8.0f)
						draw->AddRectFilled(point(bx + 4, by + 3), point(bx + fill_width - 2, by + 6),
							IM_COL32(220, 250, 255, 125), 1.5f * scale);
				}
				char percentage[16];
				std::snprintf(percentage, sizeof(percentage), "%u%%", std::min(s_loading_progress, 100u));
				draw->AddText(font, 24.0f * scale, point(bx, by + 30), IM_COL32(190, 218, 241, 255), percentage);
			}
			if (!s_loading_status.empty())
				draw->AddText(font, 24.0f * scale, point(bx, by + 66), IM_COL32(213, 232, 249, 255), s_loading_status.c_str());
			return true;
		}
		const auto menu_state = UnpackInGameMenuState(s_in_game_state.load(std::memory_order_acquire));
		if (menu_state.visible)
		{
			const unsigned selected_row = menu_state.selected;
			const unsigned max_upscale = menu_state.max_upscale;
			const unsigned upscale = menu_state.upscale;
			const unsigned aspect = menu_state.aspect;
			const bool show_performance_overlay = menu_state.show_overlay;
			const unsigned save_slot = menu_state.save_slot;
			const unsigned load_slot = menu_state.load_slot;
			std::string save_info, load_info, state_status;
			{
				std::lock_guard<std::mutex> lock(s_in_game_text_mutex);
				save_info = s_in_game_save_info;
				load_info = s_in_game_load_info;
				state_status = s_in_game_status;
			}
			ImDrawList* draw = ImGui::GetBackgroundDrawList();
			ImFont* font = ImGui::GetFont();
			const ImVec2 size = ImGui::GetIO().DisplaySize;
			const float scale = std::min(size.x / 1920.0f, size.y / 1080.0f);
			const auto point = [scale](float x, float y) { return ImVec2(x * scale, y * scale); };
			const auto image = [&](const char* name, float x, float y, float w, float h) {
				if (ImTextureData* texture = GetCoverTexture(FindUiAsset(name)))
					draw->AddImage(texture->GetTexRef(), point(x, y), point(x + w, y + h));
			};
			const ImU32 white = IM_COL32(239, 246, 253, 255);
			const ImU32 muted = IM_COL32(145, 171, 193, 255);
			const ImU32 accent = IM_COL32(45, 153, 255, 255);
			const ImU32 panel = IM_COL32(7, 24, 40, 218);
			draw->AddRectFilled(ImVec2(0, 0), size, IM_COL32(0, 5, 14, 158));
			draw->AddRectFilled(point(64, 38), point(1856, 1042), panel, 24.0f * scale);
			draw->AddRect(point(64, 38), point(1856, 1042), IM_COL32(36, 127, 204, 235), 24.0f * scale,
				2.0f * scale, 0);
			draw->AddRectFilled(point(64, 38), point(1856, 170), IM_COL32(4, 19, 34, 205), 24.0f * scale);
			draw->AddLine(point(64, 170), point(1856, 170), IM_COL32(38, 103, 157, 150), 1.0f * scale);
			image("status_controle", 126, 82, 40, 34);
			draw->AddText(font, 34.0f * scale, point(196, 82), white, "Emulator menu");
			draw->AddText(font, 18.0f * scale, point(138, 205), muted, "GAME PAUSED");
			char resolution[96];
			std::snprintf(resolution, sizeof(resolution), "Internal resolution:  < %ux >%s", upscale,
				upscale == 1 ? "  (native)" : "");
			static constexpr const char* aspect_names[] = {"Stretch", "Auto", "4:3", "16:9", "10:7"};
			char aspect_label[96];
			std::snprintf(aspect_label, sizeof(aspect_label), "Aspect ratio:  < %s >", aspect_names[std::min(aspect, 4u)]);
			char performance_label[96];
			std::snprintf(performance_label, sizeof(performance_label), "Performance overlay:  < %s >",
				show_performance_overlay ? "On" : "Off");
			char save_label[64], load_label[64], save_description[160], load_description[160];
			std::snprintf(save_label, sizeof(save_label), "Save state:  < Slot %u >", save_slot);
			std::snprintf(load_label, sizeof(load_label), "Load state:  < Slot %u >", load_slot);
			std::snprintf(save_description, sizeof(save_description), "Save the game exactly as it is now.  %s",
				save_info.c_str());
			std::snprintf(load_description, sizeof(load_description), "Continue from a saved state.  %s",
				load_info.c_str());
			const char* labels[] = {"Resume game", resolution, aspect_label, performance_label, save_label, load_label,
				"Game settings", "Return to main menu", "Exit application"};
			const char* descriptions[] = {
				"Continue emulation from the current frame",
				"Increase internal rendering quality for this session",
				"Choose the display shape used by the GS renderer",
				"Show or hide FPS, speed and timing indicators",
				save_description,
				load_description,
				"Settings saved for this game only (EE cycle rate, resolution, patches...)",
				"Close the VM and reopen the PS4SX2 game library",
				"Close the VM and exit PS4SX2"};
			static_assert(std::size(labels) == RowCount && std::size(descriptions) == RowCount);
			const auto draw_option_icon = [&](unsigned row, float cx, float cy, bool selected) {
				const ImU32 icon_bg = selected ? IM_COL32(34, 127, 214, 255) : IM_COL32(16, 55, 86, 255);
				const ImU32 icon_line = selected ? IM_COL32(231, 247, 255, 255) : IM_COL32(155, 204, 235, 255);
				draw->AddCircleFilled(point(cx, cy), 29.0f * scale, icon_bg, 32);
				draw->AddCircle(point(cx, cy), 29.0f * scale, selected ? accent : IM_COL32(49, 111, 155, 255), 32, 1.5f * scale);
				if (row == 0)
				{
					draw->AddTriangleFilled(point(cx - 7, cy - 11), point(cx - 7, cy + 11), point(cx + 13, cy), icon_line);
				}
				else if (row == 1)
				{
					draw->AddRect(point(cx - 13, cy - 13), point(cx + 13, cy + 13), icon_line, 3 * scale, 2 * scale, 0);
					draw->AddLine(point(cx - 7, cy + 6), point(cx + 7, cy + 6), icon_line, 2 * scale);
				}
				else if (row == 2)
				{
					draw->AddRect(point(cx - 15, cy - 10), point(cx + 15, cy + 10), icon_line, 3 * scale, 2 * scale, 0);
					draw->AddLine(point(cx - 8, cy - 15), point(cx + 8, cy - 15), icon_line, 2 * scale);
				}
				else if (row == 3)
				{
					draw->AddRect(point(cx - 15, cy - 9), point(cx + 15, cy + 9), icon_line, 3 * scale, 2 * scale, 0);
					draw->AddLine(point(cx - 9, cy), point(cx + 9, cy), icon_line, 2 * scale);
					draw->AddCircle(point(cx, cy), 4 * scale, icon_line, 16, 2 * scale);
				}
				else if (row == RowSaveState || row == RowLoadState)
				{
					// (AI-assisted) Floppy disk, with an arrow in (save) or out (load).
					draw->AddRect(point(cx - 13, cy - 13), point(cx + 13, cy + 13), icon_line, 3 * scale, 2 * scale, 0);
					draw->AddRectFilled(point(cx - 7, cy - 13), point(cx + 7, cy - 6), icon_line);
					const float tip = row == RowSaveState ? 7.0f : -1.0f;
					const float tail = row == RowSaveState ? -1.0f : 7.0f;
					draw->AddLine(point(cx, cy + tail), point(cx, cy + tip), icon_line, 2 * scale);
					draw->AddLine(point(cx - 4, cy + tip - (tip > tail ? 4 : -4)), point(cx, cy + tip), icon_line, 2 * scale);
					draw->AddLine(point(cx + 4, cy + tip - (tip > tail ? 4 : -4)), point(cx, cy + tip), icon_line, 2 * scale);
				}
				else if (row == RowGameSettings)
				{
					// (AI-assisted) Gear: ring plus eight teeth.
					draw->AddCircle(point(cx, cy), 9 * scale, icon_line, 20, 3 * scale);
					for (int tooth = 0; tooth < 8; tooth++)
					{
						const float angle = tooth * 0.785398f;
						draw->AddLine(point(cx + std::cos(angle) * 11, cy + std::sin(angle) * 11),
							point(cx + std::cos(angle) * 16, cy + std::sin(angle) * 16), icon_line, 4 * scale);
					}
				}
				else if (row == RowMainMenu)
				{
					draw->AddLine(point(cx - 12, cy), point(cx + 10, cy), icon_line, 3 * scale);
					draw->AddLine(point(cx - 12, cy), point(cx - 2, cy - 9), icon_line, 3 * scale);
					draw->AddLine(point(cx - 12, cy), point(cx - 2, cy + 9), icon_line, 3 * scale);
				}
				else
				{
					draw->AddLine(point(cx - 10, cy - 12), point(cx + 10, cy + 12), icon_line, 3 * scale);
					draw->AddLine(point(cx + 10, cy - 12), point(cx - 10, cy + 12), icon_line, 3 * scale);
				}
			};
			// (AI-assisted) Nine rows since Save state / Load state were added: rows are a little lower.
			for (unsigned row = 0; row < RowCount; row++)
			{
				const float y = 196.0f + row * 68.0f;
				const bool selected = selected_row == row;
				draw->AddRectFilled(point(112, y), point(1808, y + 63),
					selected ? IM_COL32(20, 77, 125, 255) : IM_COL32(11, 33, 52, 255), 10.0f * scale);
				if (selected)
					draw->AddRect(point(112, y), point(1808, y + 63), accent, 10.0f * scale, 2.0f * scale, 0);
				draw_option_icon(row, 168, y + 31, selected);
				draw->AddText(font, 24.0f * scale, point(226, y + 8), white, labels[row]);
				draw->AddText(font, 15.0f * scale, point(226, y + 39), muted, descriptions[row]);
				const char* action = nullptr;
				switch (row)
				{
					case RowResolution: action = "ADJUST"; break;
					case RowAspect: action = "SELECT"; break;
					case RowOverlay: action = "TOGGLE"; break;
					case RowSaveState: action = "SAVE"; break;
					case RowLoadState: action = "LOAD"; break;
					case RowGameSettings: action = "OPEN"; break;
					default: break;
				}
				if (action)
					draw->AddText(font, 20.0f * scale, point(1580, y + 20), selected ? white : muted, action);
			}
			// (AI-assisted) The picture of the chosen slot, over the empty part of the rows above it.
			s_gs_animating.store(false, std::memory_order_relaxed);
			if (selected_row == RowSaveState || selected_row == RowLoadState)
			{
				const unsigned slot = std::clamp(selected_row == RowSaveState ? save_slot : load_slot, 1u, SaveStateSlots);
				if (const std::string& name = s_gs_pause.slot_pictures[slot - 1]; !name.empty())
				{
					StepThemeTime();
					ImTextureData* const picture = PS4Theme::SlotPicture(name);
					s_gs_time_set = false;
					s_gs_animating.store(PS4Theme::Animating(), std::memory_order_relaxed); // until it is loaded
					if (picture && picture->Width > 0 && picture->Height > 0)
					{
						constexpr float right = 1540.0f, top = 200.0f, height = 262.0f;
						const float left = right - std::min(466.0f, height * static_cast<float>(picture->Width) / static_cast<float>(picture->Height));
						draw->AddRectFilled(point(left - 4, top - 4), point(right + 4, top + height + 4), accent, 6.0f * scale);
						draw->AddImage(picture->GetTexRef(), point(left, top), point(right, top + height));
						draw->AddRectFilled(point(left + 10, top + 10), point(left + 54, top + 54), IM_COL32(4, 19, 34, 225), 8.0f * scale);
						draw->AddText(font, 32.0f * scale, point(left + 23, top + 15), white, std::to_string(slot).c_str());
					}
				}
			}
			if (!state_status.empty())
				draw->AddText(font, 20.0f * scale, point(138, 818), IM_COL32(120, 214, 140, 255), state_status.c_str());
			char hint[128];
			std::snprintf(hint, sizeof(hint),
				"Left/Right: change value or slot   |   Resolution range: 1x-%ux (this session; Game settings saves it)", max_upscale);
		draw->AddText(font, 17.0f * scale, point(138, 852), muted, hint);
		draw->AddText(font, 17.0f * scale, point(138, 878), muted, "3x and above is experimental and intended for PS4 Pro only.");
		draw->AddText(font, 17.0f * scale, point(138, 904), muted,
			"Up/Down: select   Left/Right: change   X: confirm   Square: delete slot   Circle: resume");
			image("controle_x", 1480, 960, 30, 30);
			draw->AddText(font, 20.0f * scale, point(1524, 965), white, "Confirm");
			image("controle_bola", 1690, 960, 30, 30);
			draw->AddText(font, 20.0f * scale, point(1734, 965), muted, "Resume");
			return true;
		}
		if (!s_visible || s_items.empty())
			return false;
		// (AI-assisted) The launcher is drawn by the same Vulkan/ImGui device as
		// the emulator. Keep this path free of file I/O so a library refresh never
		// stalls the GS thread. Cover files will plug into the art slot later.
		ImDrawList* draw = ImGui::GetBackgroundDrawList();
		ImFont* font = ImGui::GetFont();
		const ImVec2 size = ImGui::GetIO().DisplaySize;
		const float scale = std::min(size.x / 1920.0f, size.y / 1080.0f);
		const ImVec2 origin((size.x - 1920 * scale) * 0.5f, (size.y - 1080 * scale) * 0.5f);
		const auto point = [&](float x, float y) { return ImVec2(origin.x + x * scale, origin.y + y * scale); };
		const auto fill = [&](float x, float y, float w, float h, ImU32 color, float radius = 12.0f) {
			draw->AddRectFilled(point(x, y), point(x + w, y + h), color, radius * scale);
		};
		const auto text = [&](float x, float baseline, float pixels, ImU32 color, const char* value) {
			draw->AddText(font, pixels * scale, point(x, baseline - pixels * 0.82f), color, value);
		};
		const auto centered_text = [&](float center_x, float baseline, float pixels, ImU32 color, const char* value) {
			const float width = font->CalcTextSizeA(pixels * scale, FLT_MAX, 0, value).x / scale;
			text(center_x - width * 0.5f, baseline, pixels, color, value);
		};
		const auto image = [&](const char* name, float x, float y, float w, float h) {
			if (ImTextureData* texture = GetCoverTexture(FindUiAsset(name)))
				draw->AddImage(texture->GetTexRef(), point(x, y), point(x + w, y + h));
		};
		const auto fit = [&](std::string value, float pixels, float width) {
			if (font->CalcTextSizeA(pixels * scale, FLT_MAX, 0, value.c_str()).x > width * scale)
			{
				do
				{
					size_t last = value.size() - 1;
					while (last > 0 && (static_cast<unsigned char>(value[last]) & 0xc0) == 0x80)
						--last;
					value.resize(last);
				} while (!value.empty() && font->CalcTextSizeA(pixels * scale, FLT_MAX, 0, (value + "…").c_str()).x > width * scale);
				value += "…";
			}
			return value;
		};
		const ImU32 white = IM_COL32(239, 246, 253, 255);
		const ImU32 muted = IM_COL32(145, 171, 193, 255);
		const ImU32 faint = IM_COL32(82, 117, 145, 255);
		const ImU32 accent = IM_COL32(45, 153, 255, 255);
		const ImU32 card_bg = IM_COL32(12, 33, 52, 255);
		const ImU32 art_a[] = {IM_COL32(29, 76, 116, 255), IM_COL32(92, 49, 58, 255),
			IM_COL32(104, 58, 35, 255), IM_COL32(38, 91, 87, 255), IM_COL32(72, 58, 120, 255)};
		const ImU32 art_b[] = {IM_COL32(8, 25, 46, 255), IM_COL32(23, 37, 63, 255),
			IM_COL32(33, 24, 47, 255), IM_COL32(14, 42, 46, 255), IM_COL32(25, 25, 67, 255)};
		draw->AddRectFilled(ImVec2(0, 0), size, IM_COL32(3, 13, 25, 255));
		// Layered navy background and restrained diagonal lighting give the menu
		// depth without adding a texture or a frame-time allocation.
		draw->AddRectFilledMultiColor(point(0, 0), point(1920, 1080), IM_COL32(9, 31, 55, 255),
			IM_COL32(2, 14, 29, 255), IM_COL32(4, 18, 34, 255), IM_COL32(1, 10, 21, 255));
		for (int i = -4; i < 9; ++i)
			draw->AddLine(point(266 + i * 108, 0), point(940 + i * 108, 1080), IM_COL32(22, 71, 119, 38), 1.0f * scale);
		draw->AddCircle(point(1680, 130), 390.0f * scale, IM_COL32(22, 92, 151, 28), 72, 2.0f * scale);
		draw->AddCircle(point(1680, 130), 310.0f * scale, IM_COL32(17, 79, 142, 24), 72, 2.0f * scale);
		fill(0, 0, 286, 1080, IM_COL32(3, 15, 28, 244), 0);
		fill(286, 0, 1634, 92, IM_COL32(4, 19, 34, 220), 0);
		draw->AddLine(point(286, 92), point(1920, 92), IM_COL32(38, 103, 157, 110), 1.0f * scale);
		image("menu_logo", 32, 0, 220, 73);
		centered_text(142, 82, 11, muted, "PLAYSTATION 2 EMULATOR");
		const size_t selected = std::min(s_selected, s_items.size() - 1);
		const Item& current = s_items[selected];
		text(348, 59, 28, white, fit(current.name, 28, 1430).c_str());
		if (PS4Release::HasUpdate())
		{
			fill(1480, 22, 408, 50, IM_COL32(8, 54, 91, 235), 10);
			draw->AddRect(point(1480, 22), point(1888, 72), IM_COL32(42, 163, 255, 225), 10 * scale,
				1.0f * scale, 0);
			char update_text[96];
			std::snprintf(update_text, sizeof(update_text), "Update available: %s", PS4Release::LatestVersion());
			text(1502, 54, 17, white, update_text);
		}
		// The sidebar changes the data source while retaining the same grid.
		static constexpr const char* sidebar_icons[] = {
			"menu_biblioteca", "menu_disc", "menu_recentes", "menu_favoritos", "menu_configuracoes"};
		static constexpr const char* sidebar_labels[] = {"Library", "Disc", "Recent", "Favorites", "Settings"};
		const unsigned active_view = static_cast<unsigned>(s_library_view);
		for (unsigned i = 0; i < ViewCount; ++i)
		{
			const float y = 164.0f + static_cast<float>(i) * 72.0f;
			const bool active = i == active_view;
			if (active)
			{
				fill(24, y, 228, 58, s_sidebar_focused ? IM_COL32(19, 91, 158, 255) : IM_COL32(13, 62, 109, 225), 10);
				draw->AddRect(point(24, y), point(252, y + 58), s_sidebar_focused ? IM_COL32(47, 164, 255, 255) : IM_COL32(35, 116, 181, 210),
					10 * scale, s_sidebar_focused ? 2.0f * scale : 1.0f * scale, 0);
			}
			image(sidebar_icons[i], 43, y + 12, 34, 34);
			text(91, y + 37, active ? 19 : 18, active ? white : muted, sidebar_labels[i]);
		}
		const size_t total_rows = (s_items.size() + GridColumns - 1) / GridColumns;
		const size_t selected_row = selected / GridColumns;
		const size_t max_first_row = total_rows > VisibleRows ? total_rows - VisibleRows : 0;
		const size_t first_row = std::min(selected_row >= VisibleRows ? selected_row - (VisibleRows - 1) : 0, max_first_row);
		const size_t first = first_row * GridColumns;
		constexpr float card_w = 270, card_h = 382;
		constexpr float grid_x = 346, grid_y = 120, column_step = 372, row_step = 400;
		const bool disc_view = s_library_view == LibraryView::Disc;
		if (disc_view)
		{
			const bool detected = current.path == PS4Disc::DevicePath;
			if (ImTextureData* cover = GetCoverTexture(current.cover); detected && cover)
			{
				constexpr float x = 620, y = 230, w = 340, h = 480;
				fill(x - 10, y - 10, w + 20, h + 20, IM_COL32(10, 37, 67, 210), 14);
				fill(x, y, w, h, card_bg, 9);
				draw->AddRect(point(x - 3, y - 3), point(x + w + 3, y + h + 3), accent, 10 * scale, 3.0f * scale, 0);
				const float fit_scale = std::min((w - 4) / cover->Width, (h - 4) / cover->Height);
				const float image_w = cover->Width * fit_scale, image_h = cover->Height * fit_scale;
				const float image_x = x + (w - image_w) * 0.5f, image_y = y + (h - image_h) * 0.5f;
				draw->AddImage(cover->GetTexRef(), point(image_x, image_y), point(image_x + image_w, image_y + image_h));
			}
			else
				image("menu_disc", 810, 280, 180, 180);
			text(1030, 340, 30, white, "Physical PS2 DVD");
			const bool copying = s_disc_copy_active.load(std::memory_order_relaxed);
			text(1030, 390, 20, muted, copying ? "Copying to /data/PS4SX2/games. Square cancels." :
			                           detected ? "Disc detected. X: start   Square: copy to an ISO" :
			                                      "Insert a DVD, then press Triangle to refresh.");
			if (copying)
			{
				// (AI-assisted) Copy progress bar.
				const float done = static_cast<float>(std::min(1000u, s_disc_copy_permille.load(std::memory_order_relaxed))) / 1000.0f;
				fill(1030, 430, 600, 14, IM_COL32(16, 55, 86, 255), 7);
				if (done > 0.0f)
					fill(1030, 430, std::max(14.0f, 600.0f * done), 14, accent, 7);
			}
		}
		for (size_t slot = 0; !disc_view && slot < VisibleItems && first + slot < s_items.size(); ++slot)
		{
			const size_t index = first + slot;
			const float x = grid_x + static_cast<float>(slot % GridColumns) * column_step;
			const float y = grid_y + static_cast<float>(slot / GridColumns) * row_step;
			const bool focused = index == selected;
			fill(x - (focused ? 11 : 7), y - (focused ? 11 : 7), card_w + (focused ? 22 : 14),
				card_h + (focused ? 24 : 14), focused ? IM_COL32(10, 37, 67, 210) : IM_COL32(5, 17, 30, 235), 14);
			fill(x, y, card_w, card_h, focused ? IM_COL32(18, 53, 86, 255) : card_bg, 9);
			if (focused)
			{
				draw->AddRect(point(x - 3, y - 3), point(x + card_w + 3, y + card_h + 3), accent, 10 * scale, 3.0f * scale, 0);
				draw->AddRect(point(x - 7, y - 7), point(x + card_w + 7, y + card_h + 7), IM_COL32(28, 128, 228, 105), 13 * scale, 2.0f * scale, 0);
			}
			// Cover slot: use the user's image from /data/PS4SX2/covers when it
			// exists. The artwork fills the complete card and the selected title
			// is shown once in the top bar.
			fill(x + 2, y + 2, card_w - 4, card_h - 4, art_b[index % 5], 7);
			if (ImTextureData* cover = GetCoverTexture(s_items[index].cover))
			{
				const float box_w = card_w - 4.0f;
				const float box_h = card_h - 4.0f;
				const float image_aspect = static_cast<float>(cover->Width) / static_cast<float>(cover->Height);
				const float box_aspect = box_w / box_h;
				float image_w = box_w;
				float image_h = box_h;
				if (image_aspect > box_aspect)
					image_h = box_w / image_aspect;
				else
					image_w = box_h * image_aspect;
				const float image_x = x + 2.0f + (box_w - image_w) * 0.5f;
				const float image_y = y + 2.0f + (box_h - image_h) * 0.5f;
				draw->AddImage(cover->GetTexRef(), point(image_x, image_y), point(image_x + image_w, image_y + image_h));
			}
			else
			{
				draw->AddRectFilledMultiColor(point(x + 2, y + 2), point(x + card_w - 2, y + card_h - 2), art_a[index % 5], art_b[index % 5],
					IM_COL32(4, 15, 28, 255), art_a[index % 5]);
				for (int stripe = 0; stripe < 4; ++stripe)
					draw->AddLine(point(x + 2, y + 80 + stripe * 66), point(x + card_w - 2, y + 42 + stripe * 66), IM_COL32(139, 207, 255, 30), 2.0f * scale);
				draw->AddCircleFilled(point(x + card_w * 0.5f, y + card_h * 0.5f), 46 * scale,
					focused ? IM_COL32(56, 151, 224, 235) : IM_COL32(35, 98, 143, 225), 48);
			}
			if (s_items[index].network)
			{
				// (AI-assisted) Game on the SMB share.
				fill(x + 10, y + 10, 58, 28, IM_COL32(3, 15, 28, 225), 8);
				text(x + 19, y + 31, 18, accent, "LAN");
			}
			if (s_items[index].favorite)
			{
				draw->AddCircleFilled(point(x + card_w - 25, y + 25), 20 * scale, IM_COL32(3, 15, 28, 225), 32);
				image("menu_favoritos", x + card_w - 39, y + 11, 28, 28);
			}
		}
		if (total_rows > VisibleRows)
		{
			constexpr float track_y = grid_y, track_h = card_h * 2.0f + (row_step - card_h);
			fill(1815, track_y, 5, track_h, IM_COL32(30, 66, 94, 180), 3);
			const float thumb_h = std::max(96.0f, track_h * static_cast<float>(VisibleRows) / static_cast<float>(total_rows));
			const float thumb_y = track_y + (track_h - thumb_h) * static_cast<float>(first_row) / static_cast<float>(max_first_row);
			fill(1815, thumb_y, 5, thumb_h, accent, 3);
		}
		if (!s_status.empty())
			text(346, 936, 17, accent, fit(s_status, 17, 1496).c_str());
		image("controle_x", 346, 1001, 30, 30);
		text(384, 1023, 16, white, "Start");
		image("controle_quadrado", 500, 1001, 30, 30);
		if (disc_view)
		{
			// (AI-assisted) Disc page: Square copies the DVD to an ISO (or cancels), Options ejects.
			const bool copying = s_disc_copy_active.load(std::memory_order_relaxed);
			text(538, 1023, 16, white, copying ? "Cancel copy" : "Copy to ISO");
			image("controle_triangulo", 700, 1001, 30, 30);
			text(738, 1023, 16, copying ? muted : white, "Refresh disc");
			image("controle_options", 870, 1001, 42, 30);
			text(920, 1023, 16, copying ? muted : white, "Game settings");
			image("controle_touchpad", 1050, 1001, 42, 30);
			text(1100, 1023, 16, copying ? muted : white, "Eject");
			image("controle_bola", 1160, 1001, 30, 30);
			text(1198, 1023, 16, muted, "Exit");
		}
		else
		{
			text(538, 1023, 16, current.path.empty() ? muted : white,
				current.favorite ? "Remove favorite" : "Add favorite");
			image("controle_triangulo", 700, 1001, 30, 30);
			text(738, 1023, 16, white, "Refresh library");
			// (AI-assisted) Options: the selected game's settings, without starting it.
			image("controle_options", 900, 1001, 42, 30);
			text(950, 1023, 16, current.path.empty() ? muted : white, "Game settings");
			image("controle_bola", 1090, 1001, 30, 30);
			text(1128, 1023, 16, muted, "Exit");
		}
		// (AI-assisted) L1/R1 switch pages from anywhere (also from the settings panel).
		image("controle_l1", 1250, 1001, 30, 30);
		image("controle_r1", 1286, 1001, 30, 30);
		text(1326, 1023, 16, white, "Switch page");
		if (s_exit_dialog_visible)
		{
			draw->AddRectFilled(ImVec2(0, 0), size, IM_COL32(0, 0, 0, 165));
			fill(398, 282, 1124, 516, IM_COL32(0, 0, 0, 120), 20);
			fill(438, 322, 1044, 436, IM_COL32(4, 17, 31, 252), 12);
			draw->AddRect(point(438, 322), point(1482, 758), IM_COL32(35, 105, 161, 225), 12 * scale,
				1.5f * scale, 0);
			image("menu_logo", 790, 338, 340, 113);
			centered_text(960, 480, 32, white, "Close PS4SX2?");
			centered_text(960, 520, 18, muted, "Are you sure you want to exit the application?");
			const auto dialog_button = [&](float x, const char* label, bool active) {
				fill(x, 580, 260, 72, active ? IM_COL32(18, 88, 153, 255) : IM_COL32(11, 34, 54, 255), 10);
				draw->AddRect(point(x, 580), point(x + 260, 652),
					active ? IM_COL32(48, 170, 255, 255) : IM_COL32(37, 80, 113, 190), 10 * scale,
					active ? 2.0f * scale : 1.0f * scale, 0);
				centered_text(x + 130, 626, 20, active ? white : muted, label);
			};
			dialog_button(670, "Exit PS4SX2", s_exit_confirm);
			dialog_button(990, "Cancel", !s_exit_confirm);
			image("controle_x", 780, 694, 28, 28);
			text(816, 715, 16, white, "Confirm");
			image("controle_bola", 995, 694, 28, 28);
			text(1031, 715, 16, muted, "Back");
		}
		return true;
	}

	void SetInGameStateText(std::string save_info, std::string load_info, std::string status)
	{
		std::lock_guard<std::mutex> lock(s_in_game_text_mutex);
		s_in_game_save_info = std::move(save_info);
		s_in_game_load_info = std::move(load_info);
		s_in_game_status = std::move(status);
	}

	void SetInGameMenu(bool visible, unsigned selected, unsigned upscale, unsigned max_upscale, unsigned aspect,
		bool show_performance_overlay, unsigned save_slot, unsigned load_slot)
	{
		const unsigned state = PackInGameMenuState({visible, selected, upscale, max_upscale, aspect,
			show_performance_overlay, save_slot, load_slot});
		s_in_game_state.store(state, std::memory_order_release);
		if (s_theme != PS4Theme::Id::Classic)
		{
			// (AI-assisted) The same values as texts for the theme.
			const bool opening = visible && !s_in_game_shown;
			s_in_game_shown = visible;
			// Back to the game (not to its settings page): it gets the graphics memory back.
			const bool release = !visible && s_in_game_art && !PS4Settings::IsOpen();
			s_in_game_art = visible || (s_in_game_art && !release);
			PS4Theme::Pause pause;
			if (visible)
			{
				static constexpr const char* aspects[] = {"Stretch", "Auto", "4:3", "16:9", "10:7"};
				static constexpr const char* sizes[] = {"1x (native)", "2x (about 720p)", "3x (about 1080p)", "4x (about 1440p)"};
				const auto slot_text = [](unsigned slot) {
					const std::string& when = s_in_game_slots[std::clamp(slot, 1u, SaveStateSlots) - 1];
					return "Slot " + std::to_string(slot) + ", " + (when.empty() ? "empty" : when);
				};
				pause.theme = s_theme;
				pause.row = selected;
				pause.title = s_launched.title;
				pause.serial = s_launched.serial;
				pause.cover = s_launched.cover;
				pause.values[RowResolution] = sizes[std::clamp(upscale, 1u, 4u) - 1];
				pause.values[RowAspect] = aspects[std::min(aspect, 4u)];
				pause.values[RowOverlay] = show_performance_overlay ? "On" : "Off";
				pause.values[RowSaveState] = slot_text(save_slot);
				pause.values[RowLoadState] = slot_text(load_slot);
				pause.save_slot = save_slot;
				pause.load_slot = load_slot;
				std::copy(s_in_game_slots.begin(), s_in_game_slots.end(), std::begin(pause.slots));
				std::copy(s_in_game_slot_pictures.begin(), s_in_game_slot_pictures.end(), std::begin(pause.slot_pictures));
				pause.minutes = LocalMinutes();
				std::lock_guard<std::mutex> lock(s_in_game_text_mutex);
				pause.status = s_in_game_status;
			}
			MTGS::RunOnGSThread([pause, visible, opening, release]() {
				if (release)
					PS4Theme::ReleaseArt();
				if (opening)
					PS4Theme::ResetPause();
				if (visible)
					s_gs_pause = pause;
				GSPresentCurrentFrame();
			});
			MTGS::WaitGS(false);
			return;
		}
		// Paused emulation produces no VSync. Queue the redraw on the GS thread
		// so every value change is visible immediately in the panel.
		const bool closed = !visible && s_in_game_shown;
		s_in_game_shown = visible;
		MTGS::RunOnGSThread([closed, pictures = visible ? s_in_game_slot_pictures : std::array<std::string, 5>{}]() {
			if (closed)
				PS4Theme::ReleaseArt(); // the pictures of the save states
			std::copy(pictures.begin(), pictures.end(), std::begin(s_gs_pause.slot_pictures));
			GSPresentCurrentFrame();
		});
		MTGS::WaitGS(false);
	}

	void ShowLoading(unsigned progress, const char* status)
	{
		const std::string text = status ? status : "";
		const bool bar = Host::GetBaseBoolSettingValue("PS4SX2", "LoadingBar", true);
		MTGS::RunOnGSThread([progress, text, bar]() {
			s_visible = false;
			s_loading_visible = true;
			s_loading_carousel = false;
			s_loading_bar = bar;
			s_loading_progress = std::min(progress, 100u);
			s_loading_status = text;
			GSPresentCurrentFrame();
		});
		MTGS::WaitGS(false);
	}

	void HideLoading()
	{
		PS4MenuArt::AllowShare(false); // the game may need the network for itself
		MTGS::RunOnGSThread([]() {
			PS4Theme::ReleaseArt(); // (AI-assisted) the graphics memory is for the game now
			s_loading_visible = false;
			s_loading_carousel = false;
			s_loading_progress = 0;
			s_loading_status.clear();
		});
		MTGS::WaitGS(false);
	}
} // namespace PS4GameMenu
