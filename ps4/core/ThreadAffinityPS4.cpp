// SPDX-License-Identifier: GPL-3.0+

#include "ThreadAffinityPS4.h"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <pthread.h>
#include <unistd.h>

// OpenOrbis's public header declares these without parameters. Use the ABI
// verified by DolphinPS4 until the SDK declaration is corrected.
extern "C" void* scePthreadSelf();
extern "C" int scePthreadSetaffinity(void* thread, unsigned long long mask);
extern "C" int scePthreadGetaffinity(void* thread, unsigned long long* mask);

namespace PS4ThreadAffinity
{
	static bool IsEnabled()
	{
		static std::atomic<int> enabled{-1};
		int value = enabled.load(std::memory_order_acquire);
		if (value >= 0)
			return value != 0;

		value = access("/data/PS4SX2/vm-no-thread-affinity", F_OK) == 0 ? 0 : 1;
		enabled.store(value, std::memory_order_release);
		return value != 0;
	}

	// (AI-assisted) Marker vm-cores-one-module: GS on core 1, so EE (2), VU1 (3) and GS share
	// one Jaguar module (cores 0-3) and its L2 cache; the EE/VU1 -> GS ring no longer crosses
	// modules. The DVD reader moves to core 6 and helper threads to cores 0, 4 and 6.
	// Needs proper testing on the console: the module may also get too full.
	static bool OneModuleLayout()
	{
		static std::atomic<int> one_module{-1};
		int value = one_module.load(std::memory_order_acquire);
		if (value < 0)
		{
			value = access("/data/PS4SX2/vm-cores-one-module", F_OK) == 0 ? 1 : 0;
			one_module.store(value, std::memory_order_release);
		}
		return value != 0;
	}

	static int LayoutCore(const char* role, int core)
	{
		if (!OneModuleLayout())
			return core;
		if (std::strcmp(role, "GS") == 0)
			return 1;
		if (std::strcmp(role, "DVD") == 0)
			return 6;
		return core;
	}

	void PinCurrentThread(const char* role, int requested_core)
	{
		if (!IsEnabled())
		{
			std::printf("PS4 thread affinity: %s left to scheduler (disabled by marker)\n", role);
			std::fflush(stdout);
			return;
		}

		const int core = LayoutCore(role, requested_core);
		const unsigned long long mask = 1ULL << core;
		const int result = scePthreadSetaffinity(scePthreadSelf(), mask);
		// (AI-assisted) Core placement needs proper testing across base/Pro consoles.
		std::printf("PS4 thread affinity: %s core=%d mask=0x%llx sce_result=0x%x\n", role, core, mask, result);
		std::fflush(stdout);
	}

	void ConfineCurrentThreadToHelperCores(const char* role)
	{
		if (!IsEnabled() || access("/data/PS4SX2/vm-no-helper-cores", F_OK) == 0)
		{
			std::printf("PS4 thread affinity: %s helper cores off (marker)\n", role);
			std::fflush(stdout);
			return;
		}

		// (AI-assisted) Needs proper testing on the console: whether new threads inherit the
		// mask is checked by LogCurrentThreadAffinity in the logger thread.
		const bool one_module = OneModuleLayout();
		const unsigned long long with_seventh = one_module ?
			((1ULL << 0) | (1ULL << 4) | (1ULL << 6)) : ((1ULL << 0) | (1ULL << 1) | (1ULL << 6));
		const unsigned long long without_seventh = one_module ?
			((1ULL << 0) | (1ULL << 4)) : ((1ULL << 0) | (1ULL << 1));
		std::printf("PS4 thread affinity: layout=%s\n", one_module ? "one-module (GS core 1, DVD core 6)" : "default");
		unsigned long long mask = with_seventh;
		int result = scePthreadSetaffinity(scePthreadSelf(), mask);
		if (result != 0)
		{
			std::printf("PS4 thread affinity: %s helper mask=0x%llx refused sce_result=0x%x\n", role, mask, result);
			mask = without_seventh;
			result = scePthreadSetaffinity(scePthreadSelf(), mask);
		}
		std::printf("PS4 thread affinity: %s helper cores mask=0x%llx sce_result=0x%x\n", role, mask, result);
		std::fflush(stdout);
	}

	void ConfineCurrentThreadNearVU1(const char* role)
	{
		if (!IsEnabled())
			return;
		const unsigned long long mask = OneModuleLayout() ? (1ULL << 0) : ((1ULL << 0) | (1ULL << 1));
		const int result = scePthreadSetaffinity(scePthreadSelf(), mask);
		std::printf("PS4 thread affinity: %s cores near VU1 mask=0x%llx sce_result=0x%x\n", role, mask, result);
		std::fflush(stdout);
	}

	void LogCurrentThreadAffinity(const char* role)
	{
		unsigned long long mask = 0;
		const int result = scePthreadGetaffinity(scePthreadSelf(), &mask);
		std::printf("PS4 thread affinity check: %s mask=0x%llx sce_result=0x%x\n", role, mask, result);
		std::fflush(stdout);
	}
} // namespace PS4ThreadAffinity
