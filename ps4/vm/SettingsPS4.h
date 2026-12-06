// SPDX-License-Identifier: GPL-3.0+
// (AI-assisted) PS4SX2 settings pages: one panel for the global settings (library sidebar "Settings")
// and for the settings of the running game (L3+R3 menu, "Game settings").
// - Global values are saved in /data/PS4SX2/settings.ini and applied over the port's defaults and
//   marker files at start-up (ApplyGlobal).
// - Per-game values go into PCSX2's own game settings file
//   (/data/PS4SX2/gamesettings/<SERIAL>_<CRC>.ini) and are applied at once (VMManager::ReloadGameSettings).
// The model and input run on the CPU thread; drawing happens on the GS thread from a copied snapshot.
// Needs proper testing on the console.
#pragma once

class SettingsInterface;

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
	};

	// RunVM, after the defaults and marker files, before CPUThreadInitialize.
	void ApplyGlobal(SettingsInterface& base);

	bool IsOpen();
	// Library menu (no VM running).
	void OpenGlobal();
	// L3+R3 menu with the VM paused; false when no game is identified (serial/CRC unknown).
	bool OpenGame();
	// CPU thread. Returns false once the panel has closed itself (Circle).
	bool HandleInput(Input input);
	void Close();

	// GS thread, from PS4GameMenu::Render. True when the panel was drawn.
	bool Render();
} // namespace PS4Settings
