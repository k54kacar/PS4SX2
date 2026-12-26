// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#pragma once

// (AI-assisted) A small picture that the game reads back from the GS in every frame, one frame late.
// 24 The Game shrinks each frame to 16x16 pixels and reads those back for the average brightness of the picture. For
// that the EE thread waited 3 ms per frame for the GS thread and the GPU. Such a small picture (at most 1 KB), read
// with the same settings once per frame for several frames, now comes from the frame before, and the GS thread
// fetches the new one in its own time. Everything else is read exactly as before.
// Off with /data/PS4SX2/vm-no-late-read-back. Needs proper testing on other games.

#include <atomic>
#include <cstdint>
#include <cstring>

namespace PS4LateReadBack
{
	inline bool s_on = false;

	struct Request
	{
		std::uint64_t buffer = 0, position = 0, size = 0; // BITBLTBUF, TRXPOS, TRXREG
		std::uint32_t quadwords = 0;
		bool operator==(const Request& other) const
		{
			return buffer == other.buffer && position == other.position && size == other.size && quadwords == other.quadwords;
		}
	};

	// EE thread, except Fetched().
	class Reader
	{
	public:
		static constexpr std::uint32_t MAX_QUADWORDS = 64;
		static constexpr std::uint32_t MIN_REPEATS = 8; // exact reads before the first late one
		static constexpr std::uint32_t MAX_GAP = 8; // vertical syncs between two reads

		enum class Answer
		{
			Exact, // read it now
			Keep, // read it now and give it to Kept()
			Late, // Take() gives the one of the frame before; then ask the GS thread to fill Picture()
		};

		Answer Ask(const Request& request, std::uint32_t frame)
		{
			if (request.quadwords == 0 || request.quadwords > MAX_QUADWORDS)
				return Answer::Exact;
			const std::uint32_t gap = frame - m_frame; // a loaded save state can also go back: a very large gap
			if (!(request == m_request))
			{
				if (m_repeats == 0 || gap > MAX_GAP) // the other one is no longer in use
					Start(request, frame, 1);
				return Answer::Exact;
			}
			if (gap == 0 || gap > MAX_GAP) // twice in a frame: those can be two different pictures
			{
				Start(request, frame, gap == 0 ? 0 : 1);
				return Answer::Exact;
			}
			m_frame = frame;
			if (m_repeats < MIN_REPEATS)
			{
				++m_repeats;
				return Answer::Exact;
			}
			// Not ready: the GS thread is a whole frame behind, or a reset emptied its queue.
			return m_has_last && m_ready.load(std::memory_order_acquire) ? Answer::Late : Answer::Keep;
		}

		// The caller has waited for the GS thread, so that one does not write to m_picture now.
		void Kept(const void* data)
		{
			std::memcpy(m_picture, data, m_request.quadwords * 16);
			m_ready.store(true, std::memory_order_relaxed);
			m_has_last = true;
		}

		void Take(void* data)
		{
			std::memcpy(data, m_picture, m_request.quadwords * 16);
			m_ready.store(false, std::memory_order_relaxed);
		}

		std::uint8_t* Picture() { return m_picture; }

		// GS thread, after it wrote to that address.
		void Fetched(const void* data)
		{
			if (data == m_picture)
				m_ready.store(true, std::memory_order_release);
		}

	private:
		void Start(const Request& request, std::uint32_t frame, std::uint32_t repeats)
		{
			m_request = request;
			m_frame = frame;
			m_repeats = repeats;
			m_has_last = false;
		}

		Request m_request;
		std::uint32_t m_frame = 0, m_repeats = 0;
		bool m_has_last = false;
		std::atomic<bool> m_ready{false};
		alignas(16) std::uint8_t m_picture[MAX_QUADWORDS * 16] = {};
	};
	inline Reader s_reader;
} // namespace PS4LateReadBack
