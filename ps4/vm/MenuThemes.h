// SPDX-License-Identifier: GPL-3.0+
// (AI-assisted) Menu themes: Stage, Index and Crossbar (the designs from ps4/ui-concepts). Classic is
// the original menu in GameMenu.cpp / SettingsPS4.cpp and does not use this file for drawing.
//
// This module only knows ImGui. It has no PS4, file or emulator calls, so ps4/theme-preview can build
// and draw the same code on a PC. The CPU thread (GameMenu.cpp) owns the library and the input and
// hands over plain data; everything below "Drawing" runs on the GS thread and never touches files.
#pragma once

#include "imgui.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace PS4Theme
{
	enum class Id : unsigned
	{
		Stage,
		Index,
		Crossbar,
		Classic,
	};
	inline constexpr const char* DefaultName = "stage";
	Id FromName(const std::string& name); // unknown names give Classic
	const char* Name(Id id);

	// The first five match LibraryView in GameMenu.cpp.
	enum class Page : unsigned
	{
		Library,
		Disc,
		Recent,
		Favorites,
		Settings,
		Local,
		Network,
	};
	inline constexpr unsigned PageCount = 7;

	struct Slot
	{
		unsigned number = 0;
		std::string when; // "5 min ago"
	};

	struct Game
	{
		std::string title;
		std::string serial; // SLES-51156
		std::string path;   // empty: a message instead of a game
		std::string cover;  // image file, may be empty
		bool cover_3d = false;
		bool favorite = false;
		bool network = false;
		bool disc = false;
		std::string size; // "3.2 GB", may be empty
		std::string last; // "2 days ago", may be empty
		std::vector<Slot> saves; // newest first
		unsigned own_settings = 0;
	};
	using Games = std::vector<Game>;

	// --- Navigation, CPU thread -------------------------------------------------------------------
	const std::vector<Page>& Pages(Id id);
	bool HasPage(Id id, Page page);
	Page Home(Id id); // the first page, and where Circle goes back to
	// L1/R1; Crossbar stops at its ends like the cross itself, the others go round.
	Page StepPage(Id id, Page page, int direction);
	enum class Direction
	{
		Left,
		Right,
		Up,
		Down,
	};
	// D-pad on a list of games. Returns false when the theme changes page instead (Crossbar left/right).
	bool MoveInList(Id id, Direction direction, size_t count, size_t& selected);
	char LetterOf(const std::string& title); // 'A'..'Z' or '#'
	// L2/R2: the first game of the previous/next letter, wrapping around.
	template <typename TitleAt>
	size_t JumpLetter(size_t count, size_t at, int direction, TitleAt title)
	{
		if (count == 0)
			return 0;
		const char here = LetterOf(title(at));
		if (direction > 0)
		{
			size_t next = at;
			while (next < count && LetterOf(title(next)) == here)
				next++;
			return next < count ? next : 0;
		}
		size_t previous = at;
		while (previous > 0 && LetterOf(title(previous)) == here)
			previous--;
		if (LetterOf(title(previous)) == here)
			previous = count - 1;
		const char letter = LetterOf(title(previous));
		while (previous > 0 && LetterOf(title(previous - 1)) == letter)
			previous--;
		return previous;
	}
	// Order of the pause menu rows (values of PS4GameMenu::InGameRow), and one step through it.
	inline constexpr unsigned PauseRowCount = 9;
	unsigned StepPauseRow(Id id, unsigned row, int direction);

	// --- Data for the GS thread -------------------------------------------------------------------
	struct SettingRow
	{
		enum class Kind
		{
			Header,
			Option,
			Patch,
			SaveState,
			Action,
		};
		Kind kind = Kind::Option;
		std::string label;
		std::string value;
		std::string description;
		std::vector<std::string> choices;
		int choice = -1;
		int default_choice = -1;
		bool changed = false; // set here (global: not the default; game: for this game only)
	};
	struct Settings
	{
		bool game = false;    // one game's settings instead of the ones for all games
		bool running = false; // that game is running
		std::string game_title;
		std::string status;
		std::vector<SettingRow> rows;
		size_t selected = 0;
	};

	struct Launcher
	{
		Id theme = Id::Stage;
		Page page = Page::Recent;
		std::shared_ptr<const Games> games;
		size_t selected = 0;
		size_t library_count = 0;
		bool library_complete = false; // the games on the network are in it too (or there is no share)
		size_t favorite_count = 0;
		std::string status; // toast, or the line below the disc
		bool busy = false;  // the status describes something that is still going on
		bool connected = true;
		bool exit_dialog = false;
		bool exit_confirm = false;
		bool settings_inside = false; // Crossbar: Left/Right changes the value instead of the category
		bool copying = false;
		float copy_progress = 0.0f; // 0..1
		int minutes = -1;           // local time of day, -1 unknown
		unsigned letter_jumps = 0;  // counts L2/R2, shows the letter
		unsigned slot_choice = 0;   // the chosen game's save states are open, on this slot; 0 = closed
		std::string slots[5];       // "5 min ago", empty when the slot is empty
		std::string slot_pictures[5]; // as in Pause
		std::shared_ptr<const Settings> settings; // null when closed
	};

	struct Pause
	{
		Id theme = Id::Stage;
		unsigned row = 0; // PS4GameMenu::InGameRow
		std::string title;
		std::string serial;
		std::string cover;
		std::string values[PauseRowCount]; // indexed by row, empty when the row has no value
		unsigned save_slot = 1;
		unsigned load_slot = 1;
		std::string slots[5]; // "5 min ago", empty when the slot is empty
		std::string slot_pictures[5]; // "<picture file>?<time>", empty when the slot has no picture
		std::string status;
		int minutes = -1;
	};

	struct Loading
	{
		Id theme = Id::Stage;
		Game game;
		std::string status;
		unsigned progress = 0;
		bool bar = true; // Settings > Loading bar
	};

	// --- Artwork ----------------------------------------------------------------------------------
	enum class Art : unsigned
	{
		Cover,
		Background,
		Logo,
		Screenshot,
		Screenshot2,
		SaveState,
	};
	struct ArtRequest
	{
		Art kind = Art::Cover;
		std::string file;   // Cover: the image file; SaveState: the same with "?<time>" behind it
		std::string serial; // the others: SLES-51156
		int height = 0;     // scale down to this height; 0 keeps the size
		std::string key;
	};
	struct ArtResult
	{
		std::string key;
		int width = 0; // 0: there is no such picture
		int height = 0;
		std::vector<unsigned char> pixels; // RGBA
		bool retry = false; // could not be looked up now; ask again later
	};
	// Implemented by MenuArtPS4.cpp (worker thread) and by the preview tool.
	class ArtSource
	{
	public:
		virtual ~ArtSource() = default;
		virtual void Request(ArtRequest request) = 0;
		virtual bool Take(ArtResult& result) = 0;
		virtual void Forget() = 0; // drop everything that has not been started
		virtual void Destroy(ImTextureData* texture) = 0; // releases the GPU side and deletes it
	};
	// Averages the source pixels, so small covers do not shimmer. Used by the worker.
	void ScaleDown(ArtResult& image, int height);

	// --- Drawing, GS thread -----------------------------------------------------------------------
	// Optional theme fonts: <folder>/Figtree-Regular.ttf, Figtree-Bold.ttf, Archivo-..., Lexend-...
	// Missing ones use the menu font (bold is then drawn heavier from the regular one).
	using FileExists = bool (*)(const char* path);
	unsigned LoadFonts(const char* folder, FileExists exists);

	void SetArtSource(ArtSource* source);
	void SetTime(double seconds); // before each frame; animations follow it
	void DrawLauncher(const Launcher& launcher);
	// Paused game: game_rect is where the game picture is drawn now (x1, y1, x2, y2).
	void DrawPause(const Pause& pause);
	// Settings of the running game, over the paused picture.
	void DrawPausedSettings(Id theme, const Pause& pause, const Settings& settings);
	void DrawLoading(const Loading& loading);
	// Stage shows the paused game as a card: moves the picture from its place on the TV to the card.
	// Called before the game picture is drawn. False: the picture stays where it is.
	bool PlacePausedGame(Id theme, float rect[4]);
	void RetryMissingArt(); // the share has become available
	bool Animating(); // something still moved in the last frame, draw another one
	void ResetPause();
	void ReleaseArt(); // frees every picture
	// For the Classic menu, which draws itself: a slot's picture, null while there is none. Once for each frame.
	ImTextureData* SlotPicture(const std::string& name);
	unsigned ArtTextureCount();
} // namespace PS4Theme
