// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#pragma once

// (AI-assisted) Does anything read the status flags of a VU?
//
// Every VU calculation sets the status flags, and microVU needs about a dozen host instructions for that. The speedhack
// vuFlagHack leaves them out except just before an instruction that reads them. The game database turns it off for some
// games, because they need the "sticky" flags of older calculations too: God of War II (SCES-54206), which then ran at
// 50% instead of 66% in a fight, with nothing in its VU1 memory that reads the flags at all.
// So look first: a VU1 program that is translated while no instruction in the whole program memory reads the status flags
// is made as with the speedhack. It is only used again while that is still so; otherwise the program is translated once
// more, with all flags (mVUsearchProg, microVU.cpp).
// Not covered: a program that reads flags left behind by a program from before its own upload, and the EE that reads
// VU1's status register. The speedhack, which most games use, has the same two gaps.
// Needs proper testing on other games.

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <emmintrin.h>

namespace PS4VuFlags
{
	enum Use : int { Unknown = -1, Unused = 0, Used = 1 }; // the status flags, by the programs in memory now

	inline bool s_on = false; // off with /data/PS4SX2/vm-no-flag-check
	inline std::atomic<std::uint32_t> s_scans{0}, s_programs{0}, s_without{0}; // without: programs made without the flags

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
