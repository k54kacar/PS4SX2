// SPDX-License-Identifier: GPL-3.0+
// (AI-assisted) Where the IOP part of the EE thread goes (marker /data/PS4SX2/vm-profile-iop): time in IOP code
// (psxCpu->ExecuteBlock), in the IOP event test (timers, interrupts) and in SPU2 mixing (TimeUpdate, also when it is
// called from inside IOP code), the IOP cycles run, and where the IOP stands when each slice ends (a wait loop shows as
// one hot PC). TSC ticks (~1.6 GHz on the PS4), EE thread only; logged by the GS consumer once per interval.
#pragma once

#include <cstdint>

namespace PS4IOPProfile
{
	struct State
	{
		bool enabled = false;
		std::uint64_t exec_ticks = 0, event_ticks = 0, spu2_ticks = 0, slices = 0, iop_cycles = 0;
		std::uint32_t spu2_depth = 0;
	};
	extern State s_state;

	inline std::uint64_t Now() { return __builtin_ia32_rdtsc(); }
	void SampleSliceEnd(std::uint32_t iop_pc); // EE thread
	void LogInterval(double seconds, void (*log)(const char*, ...)); // GS consumer
} // namespace PS4IOPProfile
