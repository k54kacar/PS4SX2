// SPDX-FileCopyrightText: 2026 Spyros
// SPDX-License-Identifier: GPL-3.0+

// PS5 port, Vulkan build (vk-285-8): what the EE profiler (the port's orbis_eeprof.cpp) needs
// from the EE thread's waits. The profiler samples the EE thread only while this count is 0,
// so its samples are the thread's busy time and never land in an accounted wait (the [load]
// line's waitgs, ringfull, vsyncq, waitvu, vuring and throttle). Needs proper testing.

#pragma once

#include <atomic>
#include <cstdint>

extern std::atomic<int> g_orbis_ee_waiting;

// (AI-assisted) What the EE thread waited for since the last log line ("EE waits", ps4/vm/main.cpp), in time stamp ticks.
// Only written and read by the EE thread: a wait of another thread is of the kind None.
namespace PS4EEWait
{
	enum Kind
	{
		VU1, // the VU1 thread's programs
		GS, // the GS thread's work
		Frames, // the GS thread is too many frames behind
		Ring, // no room for more work for the VU1 or GS thread
		Limiter, // the game is fast enough
		Disc, // the game file or disc
		None
	};
	struct Time
	{
		std::uint64_t ticks = 0, longest = 0, count = 0;
	};
	inline Time s_times[None];
	inline std::atomic<std::uint64_t> s_gs_since{0}; // since when the EE thread waits for the GS thread, 0 = it does not (CPUSamplerPS4.cpp)

	// Which code waited for the VU1 thread (return addresses), for the log line "EE waits for VU1". EE thread only.
	struct Place
	{
		const void* address = nullptr;
		std::uint64_t ticks = 0;
	};
	inline Place s_vu1_places[8];
	inline const void* s_vu1_place = nullptr; // set by a function that waits for its caller (vu1Finish)
	inline void WaitedForVU1(const void* address, std::uint64_t ticks)
	{
		if (s_vu1_place)
			address = s_vu1_place;
		s_vu1_place = nullptr;
		if (ticks < 16000) // 10 us
			return;
		for (Place& place : s_vu1_places)
		{
			if (place.address != address && place.address)
				continue;
			place.address = address;
			place.ticks += ticks;
			return;
		}
	}

	// Which VU1 registers VU0 programs waited for (mVUwaitMTVU), for the log line "VU0 waits for VU1 registers".
	// key: the address in VU0's memory, plus 0x10000 for a read; a write may have all the bits above set. EE thread only.
	struct Register
	{
		std::uint32_t key = 0;
		std::uint64_t count = 0, ticks = 0;
	};
	inline Register s_vu1_registers[8];
	inline void WaitedForVU1Register(std::uint32_t key, std::uint64_t ticks)
	{
		if ((key >> 16) != 1)
			key &= 0xffff;
		for (Register& entry : s_vu1_registers)
		{
			if (entry.key != key && entry.count != 0)
				continue;
			entry.key = key;
			++entry.count;
			entry.ticks += ticks;
			return;
		}
		++s_vu1_registers[7].count; // no room: shown with the last one
		s_vu1_registers[7].ticks += ticks;
	}

	// Which code waited for the GS thread (return addresses), for the log line "EE waits for the GS thread". EE thread only.
	inline Place s_gs_places[8];
	inline void WaitedForGS(const void* address, std::uint64_t ticks)
	{
		for (Place& place : s_gs_places)
		{
			if (place.address != address && place.address)
				continue;
			place.address = address;
			place.ticks += ticks;
			return;
		}
	}

	// Pictures the game reads back from the GS (MTGS::InitAndReadFIFO). EE thread only.
	struct ReadBack
	{
		std::uint64_t buffer = 0, size = 0; // BITBLTBUF and TRXREG
		std::uint64_t count = 0, late = 0, quadwords = 0, ticks = 0; // late: LateReadBackPS4.h
	};
	inline ReadBack s_read_backs[4];
	inline void ReadPictureBack(std::uint64_t buffer, std::uint64_t size, std::uint32_t quadwords, std::uint64_t ticks, bool late = false)
	{
		for (ReadBack& entry : s_read_backs)
		{
			if ((entry.buffer != buffer || entry.size != size) && entry.count != 0)
				continue;
			entry.buffer = buffer;
			entry.size = size;
			++entry.count;
			entry.late += late;
			entry.quadwords += quadwords;
			entry.ticks += ticks;
			return;
		}
	}
} // namespace PS4EEWait

struct OrbisEEWaitScope
{
	explicit OrbisEEWaitScope(PS4EEWait::Kind kind = PS4EEWait::None)
		: m_kind(kind)
		, m_start(kind == PS4EEWait::None ? 0 : __builtin_ia32_rdtsc())
	{
		g_orbis_ee_waiting.fetch_add(1, std::memory_order_relaxed);
		if (kind == PS4EEWait::GS)
			PS4EEWait::s_gs_since.store(m_start, std::memory_order_relaxed);
	}
	~OrbisEEWaitScope()
	{
		g_orbis_ee_waiting.fetch_sub(1, std::memory_order_relaxed);
		if (m_kind == PS4EEWait::None)
			return;
		if (m_kind == PS4EEWait::GS)
			PS4EEWait::s_gs_since.store(0, std::memory_order_relaxed);
		const std::uint64_t ticks = __builtin_ia32_rdtsc() - m_start;
		PS4EEWait::Time& time = PS4EEWait::s_times[m_kind];
		time.ticks += ticks;
		time.longest = ticks > time.longest ? ticks : time.longest;
		++time.count;
	}
	OrbisEEWaitScope(const OrbisEEWaitScope&) = delete;
	OrbisEEWaitScope& operator=(const OrbisEEWaitScope&) = delete;

private:
	const PS4EEWait::Kind m_kind;
	const std::uint64_t m_start;
};
