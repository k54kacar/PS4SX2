// SPDX-License-Identifier: GPL-3.0+
// (AI-assisted) Pictures for the menu themes on the PS4: a worker thread that finds, decodes and scales them.
// Covers come from the cover folder. Backgrounds, logos and screenshots are looked up in
// /data/PS4SX2/art under their OPL names (SLES_511.56_BG.png, _LGO, _SCR, _SCR2) and otherwise in the ART
// folder of the network share, which is then kept in /data/PS4SX2/art. Needs proper testing on the console.
#pragma once

#include "MenuThemes.h"

namespace PS4MenuArt
{
	PS4Theme::ArtSource& Source();
	// The share is only used after the player opened a page that reads it (All games), and not during a game.
	void AllowShare(bool allow);
} // namespace PS4MenuArt
