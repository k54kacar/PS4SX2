// SPDX-License-Identifier: GPL-3.0+
// (AI-assisted) Small controller-driven launcher for the PS4 VM frontend.
#pragma once
#include "GamePlatform.h"
#include <string>

namespace PS4GameMenu
{
	// CPU thread, after CPUThreadInitialize. Empty path means BIOS; false means exit/error.
	bool Select(int& pad, std::string& path, GamePlatform& platform);
	// (AI-assisted) Serial of the game Select returned (disc, image or network game; empty when unknown), so
	// main.cpp can read the game's own EXPERIMENTAL switches before the VM starts.
	const std::string& SelectedSerial();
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
} // namespace PS4GameMenu
