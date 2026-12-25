// SPDX-License-Identifier: GPL-3.0+
// (AI-assisted) PS4SX2 settings pages: one panel for the global settings (library sidebar "Settings")
// and for the settings of the running game (emulator menu, "Game settings").
// - Global values are saved in /data/PS4SX2/settings.ini and applied over the port's defaults and
//   marker files at start-up (ApplyGlobal).
// - Per-game values go into PCSX2's own game settings file
//   (/data/PS4SX2/gamesettings/<SERIAL>_<CRC>.ini) and are applied at once (VMManager::ReloadGameSettings).
// The model and input run on the CPU thread; drawing happens on the GS thread from a copied snapshot.
// Needs proper testing on the console.
#pragma once

#include "common/Pcsx2Types.h"

#include <memory>
#include <string>

class SettingsInterface;
namespace PS4Theme
{
	struct Settings;
}

namespace PS4Settings
{
	enum class Input
	{
		Up,
		Down,
		Left,
		Right,
		Confirm,
		Cancel,
		// (AI-assisted) The menu themes: Cross steps to the next value or does what the row says, Square
		// brings the default back, L2/R2 jump between the groups.
		Next,
		Reset,
		PreviousGroup,
		NextGroup,
	};

	// RunVM, after the defaults and marker files, before CPUThreadInitialize.
	void ApplyGlobal(SettingsInterface& base);

	bool IsOpen();
	// Library menu (no VM running).
	void OpenGlobal();
	// emulator menu with the VM paused; false when no game is identified (serial/CRC unknown).
	// `title`: as the menu shows it; the game database does not know every version.
	bool OpenGame(const std::string& title);
	// (AI-assisted) Library "Game settings" page: the same page for a game that is not running (serial and
	// CRC read from its image). Values are saved to its game file and apply when it starts.
	bool OpenGameFor(const std::string& serial, u32 crc, const std::string& title);
	bool IsGameOpen();
	// CPU thread. Returns false once the panel has closed itself (Circle).
	bool HandleInput(Input input);
	void Close();
	// CPU thread, library: Cross on a save state of a game that is not running asks to start it there. Its slot, once;
	// 0 = nothing asked.
	unsigned TakeStartSlot();
	// CPU thread: the chosen row does something (reset everything) instead of having a value.
	bool IsActionSelected();

	// (AI-assisted) The page for the menu themes (MenuThemes.h); null when closed. Any thread.
	std::shared_ptr<const PS4Theme::Settings> ThemeView();

	// GS thread, Classic menu. True when the panel was drawn.
	bool Render();
} // namespace PS4Settings
