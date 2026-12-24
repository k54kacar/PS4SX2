// SPDX-License-Identifier: GPL-3.0+
// (AI-assisted) What new game code costs the EE thread: translating blocks, adding them to the block list (part of
// translating) and clearing old ones. TSC ticks (~1.6 GHz on the PS4), written by the EE thread only; logged and
// started again once per heartbeat ("EE translation:").
#pragma once

#include <algorithm>
#include <cstdint>

struct PS4RecTimes
{
	std::uint64_t translate_ticks = 0, list_ticks = 0, clear_ticks = 0, longest_ticks = 0;
	std::uint32_t blocks = 0, clears = 0;

	static std::uint64_t Now() { return __builtin_ia32_rdtsc(); }

	void Translated(std::uint64_t ticks)
	{
		blocks++;
		translate_ticks += ticks;
		longest_ticks = std::max(longest_ticks, ticks);
	}
	void Cleared(std::uint64_t ticks)
	{
		clears++;
		clear_ticks += ticks;
	}
};
inline PS4RecTimes g_ps4_rec_times;
