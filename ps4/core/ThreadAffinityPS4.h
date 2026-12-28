// SPDX-License-Identifier: GPL-3.0+

#pragma once

namespace PS4ThreadAffinity
{
	// Pins the calling emulation worker to one of the six game CPU cores.
	// Create /data/PS4SX2/vm-no-thread-affinity to keep the system scheduler.
	void PinCurrentThread(const char* role, int core);

	// (AI-assisted) Limits the calling thread to the helper cores 0, 1 and 6 (0 and 1 if
	// the seventh core is refused), away from EE (2), VU1 (3), GS (4) and audio (5).
	// Call it on the main thread before any other thread exists: threads it creates
	// later (logger, telemetry, Vulkan driver, menu) start with this mask; emulator
	// workers still pin themselves to their own core. Same disable marker as above;
	// /data/PS4SX2/vm-no-helper-cores turns off only this one. With the marker
	// vm-cores-one-module the helpers use cores 0, 4 and 6 and GS moves to core 1.
	void ConfineCurrentThreadToHelperCores(const char* role);

	// (AI-assisted) For a thread that works together with the VU1 thread: the helper cores of VU1's own module (0 and 1),
	// which share its L2 cache. With the marker vm-cores-one-module only core 0 is left there. Same disable marker.
	void ConfineCurrentThreadNearVU1(const char* role);

	// Logs the calling thread's current core mask, to check that the mask was inherited.
	void LogCurrentThreadAffinity(const char* role);
} // namespace PS4ThreadAffinity
