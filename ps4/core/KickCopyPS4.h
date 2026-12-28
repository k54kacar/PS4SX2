// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#pragma once

// (AI-assisted) The copy of what a VU1 program draws (XGKICK), from VU1's memory to the buffer of the GS thread.
//
// That buffer is 9 MB and is written from front to back, so each part of it was last used long ago. An ordinary copy first
// reads the old contents of every cache line from memory, only to write over all of it: 5.6% of the VU1 thread in a fight of
// God of War II (build 90, ~200 MB a second). This one writes whole lines straight to memory (MOVNTDQ). The GS thread reads
// them on another processor module, so for it they were never close by.
//
// Off with /data/PS4SX2/vm-no-vu-kick-stream, read when the app starts (ps4/vm/main.cpp). Needs proper testing.

#include "common/Pcsx2Defs.h"

#include <immintrin.h>

namespace PS4KickCopy
{
	inline bool s_on = false;
	static constexpr u32 LEAST = 512; // bytes; below this the ordinary copy

	// `to`, `from` and `size` are multiples of 16. Ends with a fence: whoever sees that the packet is there also sees its data.
	static inline void Copy(u8* to_, const u8* from_, u32 size)
	{
		__m128i* to = reinterpret_cast<__m128i*>(to_);
		const __m128i* from = reinterpret_cast<const __m128i*>(from_);
		u32 quads = size / 16;
		// The first and last line are shared with other packets: ordinary writes.
		for (; quads != 0 && (reinterpret_cast<uptr>(to) & 63) != 0; quads--)
			_mm_store_si128(to++, _mm_load_si128(from++));
		for (; quads >= 4; quads -= 4, to += 4, from += 4)
		{
			const __m128i a0 = _mm_load_si128(from), a1 = _mm_load_si128(from + 1);
			const __m128i a2 = _mm_load_si128(from + 2), a3 = _mm_load_si128(from + 3);
			_mm_stream_si128(to, a0);
			_mm_stream_si128(to + 1, a1);
			_mm_stream_si128(to + 2, a2);
			_mm_stream_si128(to + 3, a3);
		}
		for (; quads != 0; quads--)
			_mm_store_si128(to++, _mm_load_si128(from++));
		_mm_sfence();
	}
} // namespace PS4KickCopy
