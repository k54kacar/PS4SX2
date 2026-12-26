// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#pragma once

// (AI-assisted) Which pages of the PS2's graphics memory still hold what a clear wrote there.
//
// With the hardware renderer the drawing happens in textures of the PS4's GPU. When a game clears its picture or depth buffer,
// GSRendererHW::ClearGSLocalMemory clears the copy in memory too, because a later upload may start from it. Nothing draws into
// that copy, so the next frame's clear nearly always writes the same values once more: 0.26 ms for a full picture, 6 times a
// frame in God of War II, 6.5% of the GS thread in a fight (PKG-89).
//
// For each page this remembers which bits of every 32 bits have a known value. A clear that would not change a page is left out.
// Everything else that writes graphics memory has to call Forget for its pages: uploads and moves (GSState.cpp), read-backs from
// the GPU (GSTextureCache.cpp), the few draws done by the CPU, loading a state and a reset. Only used by the GS thread.
//
// Off with /data/PS4SX2/vm-no-gs-clear-skip, read when the app starts (ps4/vm/main.cpp).

#include "common/Pcsx2Defs.h"

#include <atomic>
#include <cstring>

namespace PS4GSPages
{
	static constexpr u32 COUNT = 512, BLOCKS = 32; // 4 MB of 8 KB pages of 256-byte blocks

	struct Page
	{
		u32 value; // of the known bits, the others are 0
		u32 known;
	};

	inline bool s_on = false;
	inline Page s_pages[COUNT] = {};
	inline std::atomic<u64> s_written{0}, s_skipped{0}; // pages, for the log

	__forceinline_odr void Forget(u32 page) { s_pages[page & (COUNT - 1)] = {}; }

	__forceinline_odr void ForgetAll() { std::memset(s_pages, 0, sizeof(s_pages)); }

	// A page is about to be filled with (old & keep) | value, for every 32 bits. False if that changes nothing.
	__forceinline_odr bool Fill(u32 page, u32 value, u32 keep)
	{
		if (!s_on)
			return true;
		if (page >= COUNT) // past the end: the memory starts again there
		{
			Forget(page);
			return true;
		}
		Page& p = s_pages[page];
		const u32 bits = ~keep | value; // the bits that get a known value; 16-bit clears can have bits of the mask in the value
		if ((bits & ~p.known) == 0 && ((p.value ^ value) & bits) == 0)
		{
			s_skipped.store(s_skipped.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
			return false;
		}
		p.value = (p.value & ~bits) | value;
		p.known |= bits;
		s_written.store(s_written.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
		return true;
	}

	// The pages of a rectangle, for a write that is not such a clear. offset: a GSOffset.
	template <typename Offset, typename Rect>
	__forceinline_odr void Forget(const Offset& offset, const Rect& r)
	{
		if (!s_on)
			return;
		if (r.x < 0 || r.y < 0 || r.z > 2048 || r.w > 2048 || r.x >= r.z || r.y >= r.w) // goes round the edge, or not a rectangle
		{
			ForgetAll();
			return;
		}
		if (offset.bw() == 0) // every row of pages is the same one; loopPages leaves some out then
		{
			const u32 first = offset.bp() / BLOCKS;
			for (u32 page = first + r.x / 128; page <= first + (r.z - 1) / 64 + 1; page++) // pages are 64 or 128 pixels wide
				Forget(page);
			return;
		}
		offset.loopPages(r, [](u32 page) { Forget(page); });
	}
} // namespace PS4GSPages
