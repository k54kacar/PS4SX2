// SPDX-License-Identifier: GPL-3.0+
// (AI-assisted) Small controller-driven launcher for the PS4 VM frontend.
#pragma once
#include "GamePlatform.h"
#include "common/Pcsx2Types.h"
#include <array>
#include <string>

namespace PS4GameMenu
{
	// CPU thread, after CPUThreadInitialize. Empty path means BIOS; false means exit/error.
	bool Select(int& pad, std::string& path, GamePlatform& platform);
	// (AI-assisted) Serial of the game Select returned (disc, image or network game; empty when unknown), so
	// main.cpp can read the game's own EXPERIMENTAL switches before the VM starts.
	const std::string& SelectedSerial();
	const std::string& SelectedTitle(); // as the menu shows it
	// GS thread only, called from RenderOSD for the launcher or pause panel.
	bool Render();
	// CPU thread: update the full-screen boot artwork and its real startup stage.
	void ShowLoading(unsigned progress, const char* status);
	void HideLoading();
	// CPU thread: publish the pause panel and request a presentation while paused.
	void SetInGameMenu(bool visible, unsigned selected, unsigned upscale = 1, unsigned max_upscale = 1,
		unsigned aspect = 1, bool show_performance_overlay = true, unsigned save_slot = 1, unsigned load_slot = 1);
	// CPU thread: text for the Save and Load state rows (each slot's age, or empty) and the last
	// result ("Saved to slot 2"); shown with the next SetInGameMenu.
	void SetInGameStateText(std::string save_info, std::string load_info, std::string status);

	// (AI-assisted) Menu themes (MenuThemes.h). CPU thread, unless it says otherwise.
	bool Themed();
	// The save state slot to continue from after Select, 0 to start the game normally.
	unsigned ContinueSlot();
	// "Loading slot 2, saved 3 h ago"
	const std::string& ContinueText();
	// Age of each slot ("3 h ago", empty when unused), shown with the next SetInGameMenu.
	// pictures: "<picture file>?<time>" of each slot, empty when it has none.
	void SetInGameSlots(std::array<std::string, 5> when, std::array<std::string, 5> pictures);
	// One step up (-1) or down (1) in the pause menu; the themes have their own order of rows.
	unsigned StepInGameRow(unsigned row, int direction);
	// Cross, Square, L2 and R2 on a settings page of a theme. False when none of them was pressed.
	bool HandleThemeSettingsButtons(u32 pressed);
	// Paused loop: draws the next frame while something in the menu still moves.
	void RedrawInGame();
	// GS thread: a theme draws the screen, so the Classic pages must not.
	bool ThemeOnScreen();
	// GS thread: where the first notification goes on a 1080-line screen. Negative: not now, a loading screen is up.
	float NotificationTop();
	// GS thread, before the paused game is drawn: a theme may show it smaller (x1, y1, x2, y2).
	bool PlacePausedGame(float rect[4]);
} // namespace PS4GameMenu
