// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#pragma once

// (AI-assisted) Filling whole pages of the PS2's graphics memory with one value (GSRendererHW::ClearGSLocalMemory).
//
// A game clears its picture and its depth buffer every frame, nearly a megabyte each. With normal stores the processor first reads
// every line from memory, and the new ones push out half of the level 2 cache, which the EE and VU1 threads need too. In a fight
// of God of War II that was 7% of the GS thread (PKG-88), and that thread was the limit.
//
// Streaming stores go to memory at once and leave the cache alone. Where bits have to stay (24-bit colors and depth) the old value
// is still read, but it is not kept either.
//
// Off with /data/PS4SX2/vm-no-gs-stream-clears. To compare on the PS4 there is a third way, vm-gs-clear-look: it reads first and
// only writes the lines that change; the hardware renderer hardly ever writes here, so mostly nothing does. Both are read when the
// app starts (ps4/vm/main.cpp); the "GS clears" line in the log has the time.

#include "GS/GSVector.h"

namespace PS4GSClear
{
	enum class Way { Usual, Stream, Look };
	inline Way s_way = Way::Usual;

	// [begin, end), both a multiple of 64 bytes: p = (p & keep) | value; keeps: keep is not zero.
	__forceinline_odr void Fill(GSVector4i* RESTRICT begin, GSVector4i* const end, const GSVector4i& value, const GSVector4i& keep, bool keeps, bool look)
	{
		constexpr std::size_t AHEAD = 32; // 512 bytes
		const __m128i v = value, k = keep;
		if (look)
		{
			for (__m128i* p = reinterpret_cast<__m128i*>(begin); p != reinterpret_cast<__m128i*>(end); p += 4)
			{
				__m128i old[4], change = _mm_setzero_si128();
				for (int i = 0; i < 4; i++)
				{
					old[i] = _mm_load_si128(p + i);
					change = _mm_or_si128(change, _mm_xor_si128(keeps ? _mm_andnot_si128(k, old[i]) : old[i], v));
				}
				if (_mm_testz_si128(change, change))
					continue;
				for (int i = 0; i < 4; i++)
					_mm_store_si128(p + i, keeps ? _mm_or_si128(_mm_and_si128(old[i], k), v) : v);
			}
		}
		else if (keeps)
		{
			for (__m128i* p = reinterpret_cast<__m128i*>(begin); p != reinterpret_cast<__m128i*>(end); p += 4)
			{
				_mm_prefetch(reinterpret_cast<const char*>(p + AHEAD), _MM_HINT_NTA); // may be past the end: a prefetch never faults
				const __m128i a = _mm_or_si128(_mm_and_si128(_mm_load_si128(p + 0), k), v), b = _mm_or_si128(_mm_and_si128(_mm_load_si128(p + 1), k), v);
				const __m128i c = _mm_or_si128(_mm_and_si128(_mm_load_si128(p + 2), k), v), d = _mm_or_si128(_mm_and_si128(_mm_load_si128(p + 3), k), v);
				_mm_stream_si128(p + 0, a);
				_mm_stream_si128(p + 1, b);
				_mm_stream_si128(p + 2, c);
				_mm_stream_si128(p + 3, d);
			}
		}
		else
		{
			for (__m128i* p = reinterpret_cast<__m128i*>(begin); p != reinterpret_cast<__m128i*>(end); p += 4)
			{
				_mm_stream_si128(p + 0, v);
				_mm_stream_si128(p + 1, v);
				_mm_stream_si128(p + 2, v);
				_mm_stream_si128(p + 3, v);
			}
		}
	}

	// After the last Fill of a clear: another thread that is told about it has to see it.
	__forceinline_odr void Done()
	{
		if (s_way == Way::Stream)
			_mm_sfence();
	}
} // namespace PS4GSClear
