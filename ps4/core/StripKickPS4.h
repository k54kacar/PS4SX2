// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#pragma once

// (AI-assisted) The vertices of a triangle strip, a packet at a time.
//
// Most models of PS2 games come from VU1 as triangle strips, in packets with a texture coordinate, a color and a position for every
// vertex (GSState::GIFPackedRegHandlerSTQRGBAXYZ2 and ...XYZF2). The usual code goes through VertexKick for each vertex: it looks at
// settings that cannot change inside a packet, and reads and writes the counters of the vertex buffer in memory each time. In a game
// with the "autoFlush" fix it even asks for each triangle whether that fix is about it, while with the usual level it is only about
// sprites. In a fight of God of War II (which has that fix) this took about half of the GS thread, and that thread was the limit there
// (PKG-88: 95% busy, 2.3 million triangles a second).
//
// Run does the same for a whole packet, with the counters in registers and all the tests of a triangle in one comparison. It leaves
// exactly the same vertices, indices, counters and draw rectangle behind. GSState only calls it when nothing out of the ordinary can
// happen in the packet (GSState::PS4CanKickStrip); all else goes the usual way, also the first triangle of every draw.
//
// Three kinds of packets. The first is the one that has its own handler in GSState. Half of God of War II's models have an empty
// register between the texture coordinate and the color, and its shadows have no color at all: those went register by register,
// a quarter of the GS thread in a fight (PKG-89). See GSState::PS4TransferStrip.
//
// Off with /data/PS4SX2/vm-no-gs-strips, the last two kinds with vm-no-gs-more-strips, read when the app starts (ps4/vm/main.cpp).

#include "GS/GSRegs.h"
#include "GS/GSVector.h"
#include "GS/Renderers/Common/GSVertex.h"

#include <atomic>

namespace PS4StripKick
{
	inline bool s_on = false, s_more = false;
	inline bool s_once = false; // GSVertexTraceFMM.cpp: look at each vertex of a strip once, vm-no-gs-vertex-once
	inline std::atomic<u64> s_all{0}, s_vertices{0}; // written by the GS thread: all vertices of strips in packets of these formats, and the ones that went through Run

	inline void Count(std::atomic<u64>& counter, u32 n) { counter.store(counter.load(std::memory_order_relaxed) + n, std::memory_order_relaxed); }

	enum class Layout
	{
		StqRgbaXyz,
		StqNopRgbaXyz,
		StqXyz, // the color stays what it was
	};
	constexpr u32 Registers(Layout l) { return l == Layout::StqRgbaXyz ? 3 : l == Layout::StqNopRgbaXyz ? 4 : 2; }

	struct Buffers
	{
		GSVertex* vertices;
		u16* indices;
		GSVector4i* xy; // the positions of the last four vertices, [xy_tail & 3] is the next one to replace
		u32 head, tail, next, xy_tail, index_tail; // as in GSState::GSVertexBuff and GSIndexBuff
		GSVector4i rect; // the draw rectangle so far
	};

	// fog: position with fog (XYZF2), otherwise XYZ2. native: at the PS2's own resolution (GSState::m_nativeres).
	// uv_fog: m_v's UV and FOG in the upper half, zeros in the lower half. cull and in: from the scissor; cull may not be empty.
	// last: the last vertex, before (its color and Q, for StqXyz) and after. There has to be a triangle in the draw already, at most two vertices wait for a third one
	// (tail - head), and there is room for all vertices of the packet.
	template <bool fog, bool native, Layout layout>
	__forceinline void Run(Buffers& b, const GIFPackedReg* RESTRICT r, const GIFPackedReg* RESTRICT const r_end, const GSVector4i& xyof,
		const GSVector4i& cull, const GSVector4i& in, const GSVector4i& uv_fog, GSVector4i (&last)[2])
	{
		const __m128i bytes_rgba = _mm_setr_epi8(-1, -1, -1, -1, -1, -1, -1, -1, 0, 4, 8, 12, -1, -1, -1, -1);
		const __m128i smallest_q = _mm_setr_epi32(0, 0, 0, 0x00800000); // FLT_MIN
		const __m128i bytes_xyz = _mm_setr_epi8(0, 1, 4, 5, 8, 9, 10, 11, -1, -1, -1, -1, -1, -1, -1, -1);
		const __m128i bytes_xy = _mm_setr_epi8(0, 1, 4, 5, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1);
		const __m128i bytes_xyxy = _mm_setr_epi8(0, 1, -1, -1, 4, 5, -1, -1, 0, 1, -1, -1, 4, 5, -1, -1);
		constexpr u32 step = Registers(layout), at_xyz = step - 1, at_rgba = at_xyz - (layout == Layout::StqXyz ? 0 : 1);
		const __m128i q_lane = _mm_setr_epi32(0, 0, 0, -1), largest_q = _mm_setr_epi32(0, 0, 0, 0x7f7fffff); // FLT_MAX
		const __m128i old_color = last[0];
		const __m128i zf_mask = _mm_setr_epi32(0, 0, 0x00ffffff, 0xff);
		const __m128i constant = fog ? _mm_and_si128(uv_fog, _mm_setr_epi32(0, 0, -1, 0)) : static_cast<__m128i>(uv_fog);
		const __m128i ones = _mm_set1_epi32(-1);
		const __m128i fifteen = _mm_set1_epi32(15);
		// A triangle is dropped if its left or top is past the right or bottom of the scissor, or the other way round.
		// "a >= b" is "a > b - 1". At native resolution the right side is one more than hi below, otherwise it is hi.
		const __m128i cull_min = native ? _mm_add_epi32(_mm_unpacklo_epi64(cull, cull), ones) : _mm_unpacklo_epi64(cull, cull);
		const __m128i cull_max = _mm_add_epi32(_mm_unpackhi_epi64(cull, cull), ones);
		const __m128i xy_offset = xyof;

		GSVertex* const RESTRICT vertices = b.vertices;
		u16* const RESTRICT indices = b.indices;
		u32 head = b.head, tail = b.tail, next = b.next, xy_tail = b.xy_tail, index_tail = b.index_tail;
		__m128i v1 = b.xy[(xy_tail - 1) & 3], v2 = b.xy[(xy_tail - 2) & 3];
		__m128i equal12 = _mm_cmpeq_epi64(v1, v2);
		__m128i lowest = _mm_set1_epi32(0x7fffffff), highest = _mm_set1_epi32(static_cast<int>(0x80000000));
		__m128i m0 = _mm_setzero_si128(), m1 = _mm_setzero_si128();
		const u32 first_index = index_tail;

		do
		{
			// The vertex, as the usual code makes it. Q = 0 becomes FLT_MIN (see GIFPackedRegHandlerSTQ).
			const __m128i stq = _mm_loadu_si128(reinterpret_cast<const __m128i*>(&r[0]));
			const __m128i xyz = _mm_loadu_si128(reinterpret_cast<const __m128i*>(&r[at_xyz]));
			const u32 skip = r[at_xyz].U32[3] & 0x8000;
			if constexpr (layout == Layout::StqXyz)
			{
				m0 = _mm_blend_epi16(stq, old_color, 0xf0);
			}
			else
			{
				const __m128i rgba = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(&r[at_rgba])), bytes_rgba);
				m0 = _mm_blend_epi16(_mm_shuffle_epi32(stq, _MM_SHUFFLE(2, 2, 1, 0)), rgba, 0x30);
				m0 = _mm_or_si128(m0, _mm_and_si128(_mm_cmpeq_epi32(m0, _mm_setzero_si128()), smallest_q));
				if constexpr (layout == Layout::StqNopRgbaXyz) // as GIFPackedRegHandlerSTQ: NaN becomes FLT_MAX
				{
					const __m128i nan = _mm_and_si128(_mm_castps_si128(_mm_cmpunord_ps(_mm_castsi128_ps(m0), _mm_castsi128_ps(m0))), q_lane);
					m0 = _mm_blendv_epi8(m0, largest_q, nan);
				}
			}
			if constexpr (fog)
			{
				const __m128i zf = _mm_shuffle_epi32(_mm_and_si128(_mm_srli_epi32(xyz, 4), zf_mask), _MM_SHUFFLE(3, 1, 2, 0));
				m1 = _mm_or_si128(_mm_or_si128(_mm_shuffle_epi8(xyz, bytes_xy), zf), constant);
			}
			else
			{
				m1 = _mm_or_si128(_mm_shuffle_epi8(xyz, bytes_xyz), constant);
			}
			_mm_store_si128(&vertices[tail].m[0], m0);
			_mm_store_si128(&vertices[tail].m[1], m1);
			const __m128i v0 = _mm_sub_epi32(_mm_shuffle_epi8(xyz, bytes_xyxy), xy_offset);
			b.xy[xy_tail & 3] = GSVector4i(v0);
			tail++;
			xy_tail++;
			r += step;

			const __m128i equal01 = _mm_cmpeq_epi64(v0, v1), equal02 = _mm_cmpeq_epi64(v0, v2);
			const __m128i low = _mm_min_epi32(_mm_min_epi32(v0, v1), v2), high = _mm_max_epi32(_mm_max_epi32(v0, v1), v2);
			const __m128i equal = _mm_or_si128(_mm_or_si128(equal01, equal02), equal12);
			v2 = v1;
			v1 = v0;
			equal12 = equal01;
			if (tail - head < 3)
				continue;
			if (skip)
			{
				head++;
				continue;
			}

			// The rectangle around the triangle: at native resolution up to the first and last pixel centers inside it.
			__m128i lo, hi, empty;
			if constexpr (native)
			{
				lo = _mm_andnot_si128(fifteen, _mm_add_epi32(low, fifteen));
				hi = _mm_andnot_si128(fifteen, _mm_add_epi32(high, ones));
				empty = _mm_cmpgt_epi32(lo, hi);
			}
			else
			{
				lo = low;
				hi = _mm_add_epi32(high, _mm_cmpeq_epi32(_mm_and_si128(high, fifteen), _mm_setzero_si128()));
				empty = _mm_cmpgt_epi32(lo, _mm_add_epi32(hi, ones));
			}
			const __m128i outside = _mm_or_si128(_mm_cmpgt_epi32(lo, cull_max), _mm_cmpgt_epi32(cull_min, hi));
			const __m128i drop = _mm_or_si128(_mm_or_si128(equal, empty), outside);
			if (!_mm_testz_si128(drop, drop))
			{
				head++;
				continue;
			}

			if (next < head)
			{
				// Vertices were dropped: close the gap. In halves, as they were written: a whole vertex would have to wait for that.
				for (u32 i = 0; i < 2; i++)
				{
					const __m128i half = _mm_load_si128(&vertices[head + i].m[1]);
					_mm_store_si128(&vertices[next + i].m[0], _mm_load_si128(&vertices[head + i].m[0]));
					_mm_store_si128(&vertices[next + i].m[1], half);
				}
				_mm_store_si128(&vertices[next + 2].m[0], m0);
				_mm_store_si128(&vertices[next + 2].m[1], m1);
				head = next;
				tail = next + 3;
			}
			indices[index_tail + 0] = static_cast<u16>(head + 0);
			indices[index_tail + 1] = static_cast<u16>(head + 1);
			indices[index_tail + 2] = static_cast<u16>(head + 2);
			index_tail += 3;
			next = head + 3;
			head++;
			lowest = _mm_min_epi32(lowest, lo);
			highest = _mm_max_epi32(highest, hi);
		} while (r < r_end);

		b.head = head;
		b.tail = tail;
		b.next = next;
		b.xy_tail = xy_tail;
		b.index_tail = index_tail;
		last[0] = GSVector4i(m0);
		last[1] = GSVector4i(m1);
		if (index_tail != first_index)
		{
			// In whole pixels, the right and bottom one further.
			const __m128i rect = _mm_add_epi32(_mm_srai_epi32(_mm_unpacklo_epi64(lowest, highest), 4), _mm_setr_epi32(0, 0, 1, 1));
			b.rect = b.rect.runion(GSVector4i(rect)).rintersect(in);
		}
	}
} // namespace PS4StripKick
