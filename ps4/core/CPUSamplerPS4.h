// SPDX-License-Identifier: GPL-3.0+
// (AI-assisted) Where the EE thread really spends its time, in the emulator's own code as well as in translated code
// (marker /data/PS4SX2/vm-profile-cpu, read when a game starts). A helper thread interrupts the EE thread about 1000
// times a second (SIGPROF) and notes the address it was at; every 10 seconds the counts go to
// /data/PS4SX2/logs/cpu-samples.txt. The addresses are looked up on a PC in the symbols of the same build. When the game
// ends, cpu-blocks.txt gets the list of translated blocks, to find the game's code that belongs to an address.
// The method is that of ps4/runtime/ps4_sampler.cpp (DolphinPS4), which nothing starts here: it also copies the game's
// memory to disk, and this only needs addresses.
#pragma once

namespace PS4CPUSampler
{
	void Start(); // on the EE thread, before the game runs; does nothing without the marker
	void Stop(); // on the EE thread, before it ends
} // namespace PS4CPUSampler
