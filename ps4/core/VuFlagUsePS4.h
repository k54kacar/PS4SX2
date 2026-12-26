// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#pragma once

// (AI-assisted) Flags of the VUs that nothing reads: do not make them.
//
// 1. Does anything read the status flags of VU1?
//
// Every VU calculation sets the status flags, and microVU needs about a dozen host instructions for that. The speedhack
// vuFlagHack leaves them out except just before an instruction that reads them. The game database turns it off for some
// games, because they need the "sticky" flags of older calculations too: God of War II (SCES-54206), which then ran at
// 50% instead of 66% in a fight, with nothing in its VU1 memory that reads the flags at all.
// So look first: a VU1 program that is translated while no instruction in the whole program memory reads the status flags
// is made as with the speedhack, and does not put them in order for a jump to an unknown address either (mVUallFlags;
// also in games that use the speedhack). It is only used again while that is still so; otherwise the program is translated once
// more, with all flags (mVUsearchProg, microVU.cpp).
// Not covered: a program that reads flags left behind by a program from before its own upload, and the EE that reads
// VU1's status register. The speedhack, which most games use, has the same two gaps.
//
// 2. Which exit of a VU1 block needs flags?
//
// A block that ends in a conditional branch made the flags for both exits. The loops that God of War II draws its models
// with go round for every vertex and end in a jump to an unknown address, for which all flags have to be right: so they were
// made every time round, about 11% of the VU1 thread's time. Now every exit gets its own flags. The mac flags of the last
// calculations are made on the exit that needs them, from the results that the block keeps in microVU::macResult
// (mVUcheckExits and mVUmacFromResults in microVU_Flags.inl, condBranchExits in microVU_Branch.inl). This guesses nothing:
// a block still gets the same flags as before whenever microVU's own look ahead (mVUflagPass) says that it may read them.
// Needs proper testing on other games.

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <emmintrin.h>

namespace PS4VuFlags
{
	enum Use : int { Unknown = -1, Unused = 0, Used = 1 }; // the status flags, by the programs in memory now

	inline bool s_on = false; // 1: off with /data/PS4SX2/vm-no-flag-check
	inline bool s_exits = false; // 2: off with /data/PS4SX2/vm-no-exit-flags
	inline std::atomic<std::uint32_t> s_scans{0}, s_programs{0}, s_without{0}; // without: programs made without the flags
	inline std::atomic<std::uint32_t> s_branches{0}, s_later{0}; // branches made with different flags per exit; and with mac flags made on the exit

	// FSEQ, FSAND or FSOR in the lower half of any of the 8-byte instructions. A number (I bit) that looks like one
	// counts too: that only costs speed. The memory has to be aligned to 16 bytes, and so does its size.
	inline bool ReadsStatus(const void* micro, std::size_t bytes)
	{
		const __m128i* const data = static_cast<const __m128i*>(micro);
		const __m128i op7 = _mm_set1_epi32(static_cast<int>(0xFE000000)), op6 = _mm_set1_epi32(static_cast<int>(0xFC000000));
		const __m128i fseq = _mm_set1_epi32(0x14 << 25), fsand_fsor = _mm_set1_epi32(0x16 << 25);
		__m128i found = _mm_setzero_si128();
		for (std::size_t i = 0; i < bytes / sizeof(__m128i); i++)
		{
			const __m128i code = _mm_load_si128(data + i);
			found = _mm_or_si128(found, _mm_or_si128(_mm_cmpeq_epi32(_mm_and_si128(code, op7), fseq),
											_mm_cmpeq_epi32(_mm_and_si128(code, op6), fsand_fsor)));
		}
		return (_mm_movemask_ps(_mm_castsi128_ps(found)) & 0x5) != 0; // the lower halves only
	}
} // namespace PS4VuFlags
