// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#pragma once

// (AI-assisted) The flags of the VU0 calculations that the EE does itself (COP2 instructions, "macro mode").
//
// Every such calculation sets VU0's status and mac flags, for which microVU needs about 35 host instructions: more than for the
// calculation. The speedhack vuFlagHack leaves out the ones that are replaced before anything can read them, but it also gives up
// some of the "sticky" status bits, that remember whether a flag was set by any older calculation, and the game database turns it
// off for some games. One of those is God of War II. In a fight there (PKG-86) about a tenth of the EE thread went to these flags,
// and no instruction in the game's memory reads them.
//
// So for games without the speedhack: as long as no code that reads the status flags has been met, only the last calculation of
// every EE block makes flags. At the end of a block the mac flags and the plain status bits are right then, always; only
// sticky bits can be missing. The first time that one of these is met, everything is translated again with all flags:
//   - an EE block with CFC2 from the status register, or with CTC2 to it (a game clears the sticky bits before it is going to use
//     them; the PS2's own system code below 1 MB does so once when it starts, and does not count);
//   - the start of a VU0 program while any instruction in VU0's program memory reads status or mac flags.
// Not covered: sticky bits from before the first CFC2 in a game that never cleared them, also when they come from a saved state.
// Off with /data/PS4SX2/vm-no-macro-flag-check.

#include <atomic>
#include <cstddef>
#include <cstdint>

namespace PS4MacroFlags
{
	inline bool s_on = false;
	inline bool s_all = false; // EE thread: something reads the flags, so all of them are made, until the next game
	inline bool s_vu0_seen = false; // EE thread: VU0's program memory has been looked at since it last changed
	inline std::atomic<std::uint32_t> s_made{0}, s_left_out{0}; // calculations translated with and without flags
	inline std::atomic<std::uint32_t> s_reader{0}; // what asked for all flags: the address of the EE block, or 1 for a VU0 program

	inline void Start(bool on)
	{
		s_on = on;
		s_all = s_vu0_seen = false;
		s_made = s_left_out = s_reader = 0;
	}

	inline bool LeaveOut() { return s_on && !s_all; }

	inline void NeedAll(std::uint32_t reader)
	{
		s_all = true;
		s_reader.store(reader, std::memory_order_relaxed);
	}

	// A branch that skips the instruction behind it when it is not taken (BEQL, BNEL, BLEZL, BGTZL, and the ones with a 2, 3, 0x12 or
	// 0x13 in rt): that instruction may be the last calculation of the block, or not run at all.
	inline bool IsLikelyBranch(std::uint32_t code)
	{
		const std::uint32_t op = code >> 26, rs = code >> 21 & 31, rt = code >> 16 & 31;
		return (op >= 0x14 && op <= 0x17) || (op == 1 && (rt & 0x0e) == 2) || (op >= 0x10 && op <= 0x12 && rs == 8 && (rt & 2));
	}

	// Does this EE instruction use the status register? system: the PS2's own code
	inline bool UsesStatus(std::uint32_t code, bool system)
	{
		const std::uint32_t move = code >> 21, reg = code >> 11 & 31; // COP2 with rs = 2 (CFC2) or 6 (CTC2)
		return reg == 16 && (move == (022u << 5 | 2) || (move == (022u << 5 | 6) && !system));
	}

	// FSEQ, FSAND, FSOR, FMEQ, FMAND or FMOR in the lower half of any of the 8-byte instructions of VU0. A number (I bit) that looks like one
	// counts too: that only costs speed.
	inline bool ProgramReads(const void* micro, std::size_t bytes)
	{
		const std::uint32_t* const code = static_cast<const std::uint32_t*>(micro);
		for (std::size_t i = 0; i < bytes / 4; i += 2)
		{
			const std::uint32_t op = code[i] >> 25;
			if (op == 0x14 || op == 0x16 || op == 0x17 || op == 0x18 || op == 0x1A || op == 0x1B)
				return true;
		}
		return false;
	}

	// At the start of a VU0 program: does it, or another one in the memory, need all flags from now on?
	inline bool ProgramNeedsAll(const void* micro, std::size_t bytes)
	{
		if (!LeaveOut() || s_vu0_seen)
			return false;
		s_vu0_seen = true;
		return ProgramReads(micro, bytes);
	}
} // namespace PS4MacroFlags
