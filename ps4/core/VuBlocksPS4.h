// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#pragma once

// (AI-assisted) The work of microVU around the calculations of a VU program: the start and end of every translated block.
//
// Measured in a fight of God of War II (PKG-84, 13,190 samples of the VU1 thread): the VU1 thread sets the speed there, and
// these four took about a sixth of its time. All four do what microVU did before, in another way.
//
// cold_exits   Every block starts with "are there cycles left?". The code for "no" is about 255 bytes and hardly ever runs, but it
//              stood between the test and the block: a third of all code, in a program that does not fit in the
//              instruction cache (32 KB) by far. It now goes to an area of its own at the end of the code cache.
// flag_moves   The end of a block puts the last 4 mac and clip flags in order, with one 128-bit load. That has to wait until the
//              32-bit flag that was just written has reached the L1 cache. Now each flag is moved by itself, and an order that
//              is right already is left alone.
// near_jumps   A jump to an address in a register (JR, JALR) called a C++ function that looks up where the target's code is. The
//              translated code now looks that up itself, and only calls the function for a target it has not seen yet.
// short_clear  Every upload of a VU program cleared a table of 32 KB, as large as the whole L1 data cache. Now only the entries that
//              were filled in are cleared.
//
// Each has a switch: a file in /data/PS4SX2, read when the app starts (ps4/vm/main.cpp).

#include <atomic>
#include <cstdint>

namespace PS4VuBlocks
{
	struct Parts
	{
		bool cold_exits; // off with vm-no-vu-cold-exits
		bool flag_moves; // off with vm-no-vu-flag-moves
		bool near_jumps; // off with vm-no-vu-near-jumps
		bool short_clear; // off with vm-no-vu-short-clear
	};
	inline Parts s_on{};

	// Both VUs, counted when a block is translated. inside: the area for the exits was full, so the code stands in between.
	inline std::atomic<std::uint32_t> s_apart{0}, s_inside{0}, s_jumps{0};
} // namespace PS4VuBlocks
