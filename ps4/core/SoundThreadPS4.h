// SPDX-License-Identifier: GPL-3.0+
// (AI-assisted) Mixes whole blocks of SPU2 samples on a helper core while the EE thread goes on with the game.
//
// One block is out at a time. The EE thread owns all SPU2 state, except while a block is out: then the thread that claimed
// the block owns it. Sync() takes the state back and has to run before anything on the EE thread looks at or changes it.
// A block that the worker has not picked up yet is mixed by the EE thread itself, so a late worker cannot hold up the game.
#pragma once

#include <cstdint>

namespace PS4SoundThread
{
	extern bool enabled; // Settings > EXPERIMENTAL > Sound on its own core; set before the VM starts

	void Start(void (*mix)(std::uint32_t count)); // EE thread; without a thread Submit() returns false
	void Stop(); // EE thread, also brings the last block home
	bool Submit(std::uint32_t count, std::uint32_t end_position); // EE thread, only after Sync()

	namespace Detail
	{
		extern bool block_out; // EE thread only
		extern std::uint32_t block_end; // EE thread only
		void Take();
	}
	inline void Sync() // EE thread
	{
		if (Detail::block_out) [[unlikely]]
			Detail::Take();
	}
	// OutPos as it will be when the block that is out has been mixed, without waiting for it.
	inline std::uint32_t Position(std::uint32_t current) { return Detail::block_out ? Detail::block_end : current; }

	void CountMixedOnEE(std::uint32_t samples); // for the log
	void LogInterval(double seconds, void (*log)(const char*, ...)); // GS consumer
} // namespace PS4SoundThread
