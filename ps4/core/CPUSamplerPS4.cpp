// SPDX-License-Identifier: GPL-3.0+
// (AI-assisted) See CPUSamplerPS4.h.
#include "CPUSamplerPS4.h"
#include "ThreadAffinityPS4.h"

#include "Memory.h"

#include <algorithm>
#include <atomic>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <pthread.h>
#include <unistd.h>

extern "C" char __text_start[]; // the start of the program's code (as in ps4/runtime/ps4_crashlog.cpp)

namespace PS4CPUSampler
{
	namespace
	{
		constexpr u32 MAX_SAMPLES = 16384; // 10 seconds at 1000 a second fit
		constexpr u32 MAX_LINES = 5000;
		constexpr u32 RIP_OFFSET = 0x40 + 0xa0; // in the PS4's signal context, as in ps4/vm/PlatformVM.cpp
		constexpr int SIGNAL = 27, FLAGS = 0x40 | 0x02; // SIGPROF, SA_SIGINFO | SA_RESTART, as the PS4's kernel numbers them

		pthread_t s_ee_thread;
		pthread_t s_sampler_thread;
		std::atomic<bool> s_run{false};
		std::atomic<u32> s_count{0};
		u64 s_samples[MAX_SAMPLES]; // written by the signal handler on the EE thread
		u64 s_sorted[MAX_SAMPLES];

		void Handler(int, siginfo_t*, void* context)
		{
			if (!context || !pthread_equal(pthread_self(), s_ee_thread))
				return;
			const u32 n = s_count.load(std::memory_order_relaxed);
			if (n >= MAX_SAMPLES)
				return;
			std::memcpy(&s_samples[n], static_cast<const u8*>(context) + RIP_OFFSET, sizeof(u64));
			s_count.store(n + 1, std::memory_order_release);
		}

		// One window: "== <number> samples=<n>", then "<address> <count>", the most frequent first.
		void Report(std::FILE* file, u32 window)
		{
			struct Line { u64 address; u32 count; };
			static Line lines[MAX_SAMPLES];
			const u32 n = std::min(s_count.load(std::memory_order_acquire), MAX_SAMPLES);
			std::memcpy(s_sorted, s_samples, n * sizeof(u64));
			s_count.store(0, std::memory_order_release);
			std::sort(s_sorted, s_sorted + n);
			u32 count = 0;
			for (u32 i = 0; i < n; i++)
			{
				if (count == 0 || lines[count - 1].address != s_sorted[i])
					lines[count++] = {s_sorted[i], 0};
				lines[count - 1].count++;
			}
			std::sort(lines, lines + count, [](const Line& a, const Line& b) { return a.count > b.count; });
			std::fprintf(file, "== %u samples=%u addresses=%u\n", window, n, count);
			for (u32 i = 0; i < std::min(count, MAX_LINES); i++)
				std::fprintf(file, "%llx %u\n", static_cast<unsigned long long>(lines[i].address), lines[i].count);
			std::fflush(file);
		}

		void* SamplerThread(void* file_pointer)
		{
			PS4ThreadAffinity::ConfineCurrentThreadToHelperCores("CPU sampler");
			std::FILE* const file = static_cast<std::FILE*>(file_pointer);
			for (u32 window = 0; s_run.load(std::memory_order_acquire); window++)
			{
				for (u32 i = 0; i < 9000 && s_run.load(std::memory_order_acquire); i++) // 9000 sleeps take ~10 seconds
				{
					usleep(1000);
					pthread_kill(s_ee_thread, SIGNAL);
				}
				usleep(2000); // the last signal has been handled by then
				Report(file, window);
			}
			std::fclose(file);
			return nullptr;
		}
	} // namespace

	void Start()
	{
		if (s_run.load(std::memory_order_acquire) || access("/data/PS4SX2/vm-profile-cpu", F_OK) != 0)
			return;
		std::FILE* const file = std::fopen("/data/PS4SX2/logs/cpu-samples.txt", "wb");
		if (!file)
			return;
		const auto address = [](const void* p) { return static_cast<unsigned long long>(reinterpret_cast<uptr>(p)); };
		std::fprintf(file, "text %llx\n", address(__text_start));
		std::fprintf(file, "EE-code %llx %llx\n", address(SysMemory::GetEERec()), address(SysMemory::GetEERecEnd()));
		std::fprintf(file, "IOP-code %llx %llx\n", address(SysMemory::GetIOPRec()), address(SysMemory::GetIOPRecEnd()));
		std::fprintf(file, "VU0-code %llx %llx\n", address(SysMemory::GetVU0Rec()), address(SysMemory::GetVU0RecEnd()));
		std::fprintf(file, "VU1-code %llx %llx\n", address(SysMemory::GetVU1Rec()), address(SysMemory::GetVU1RecEnd()));
		std::fprintf(file, "VIF-code %llx %llx\n", address(SysMemory::GetVIFUnpackRec()), address(SysMemory::GetVIFUnpackRecEnd()));

		struct sigaction action{};
		sigemptyset(&action.sa_mask);
		action.sa_flags = FLAGS;
		action.sa_sigaction = Handler;
		s_ee_thread = pthread_self();
		s_count.store(0, std::memory_order_release);
		if (sigaction(SIGNAL, &action, nullptr) != 0) // stays installed: a late signal must not end the app
		{
			std::fclose(file);
			return;
		}
		s_run.store(true, std::memory_order_release);
		if (pthread_create(&s_sampler_thread, nullptr, SamplerThread, file) != 0)
		{
			s_run.store(false, std::memory_order_release);
			std::fclose(file);
		}
	}

	void Stop()
	{
		if (s_run.exchange(false, std::memory_order_acq_rel))
			pthread_join(s_sampler_thread, nullptr);
	}
} // namespace PS4CPUSampler
