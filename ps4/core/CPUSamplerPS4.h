// SPDX-License-Identifier: GPL-3.0+
// (AI-assisted) Where the EE thread really spends its time, in the emulator's own code as well as in translated code
// (marker /data/PS4SX2/vm-profile-cpu, read when a game starts). A helper thread interrupts the EE thread about 1000
// times a second (SIGPROF) and notes the address it was at; every 10 seconds the counts go to
// /data/PS4SX2/logs/cpu-samples.txt. The addresses are looked up on a PC in the symbols of the same build. When the game
// ends, cpu-blocks.txt gets the list of translated blocks, to find the game's code that belongs to an address.
// The method is that of ps4/runtime/ps4_sampler.cpp (DolphinPS4), which nothing starts here: it also copies the game's
// memory to disk, and this only needs addresses.
//
// With the marker vm-profile-vu1 instead, the same for the VU1 thread. When the game ends, vu1dump-<n>.bin in the same
// folder gets the VU1 programs and their translated code (OrbisVU1Dump, microVU.cpp).
//
// With the marker vm-profile-gs-code instead, the same for the GS thread, which makes the picture (only cpu-samples.txt).
//
// Freezes: when the EE thread has waited 20 ms for the GS thread, gs-freezes.txt gets every 4 ms where the GS and VU1
// threads are and which of the program's functions are on their stacks.
#pragma once

#include <atomic>
#include <cstdint>

namespace PS4CPUSampler
{
	enum Watched { GSThread, VU1Thread, WatchedCount };
	inline std::atomic<std::uintptr_t> s_stack_top[WatchedCount] = {}; // set by the thread itself: how far its stack may be read
	inline void ThreadStarted(Watched thread) { s_stack_top[thread].store(reinterpret_cast<std::uintptr_t>(__builtin_frame_address(0)), std::memory_order_relaxed); }

	void Start(); // on the EE thread, before the game runs; does nothing without the marker
	void Stop(); // on the EE thread, before it ends
} // namespace PS4CPUSampler
