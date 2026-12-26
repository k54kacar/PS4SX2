// SPDX-License-Identifier: GPL-3.0+
// (AI-assisted) See CPUSamplerPS4.h.
#include "CPUSamplerPS4.h"
#include "ThreadAffinityPS4.h"

#include "Memory.h"
#include "MTGS.h"
#include "MTVU.h"
#include "OrbisEEProf.h"

#include <algorithm>
#include <atomic>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <new>
#include <pthread.h>
#include <unistd.h>

void PS4WriteBlockList(std::FILE* file); // pcsx2/x86/ix86-32/iR5900.cpp
void OrbisVU1Dump(); // pcsx2/x86/microVU.cpp

extern "C" char __text_start[]; // the start of the program's code (as in ps4/runtime/ps4_crashlog.cpp)

namespace PS4CPUSampler
{
	namespace
	{
		constexpr u32 MAX_SAMPLES = 16384; // 10 seconds at 1000 a second fit
		constexpr u32 MAX_LINES = 5000;
		constexpr u32 RSP_OFFSET = 0x40 + 0xb8;
		constexpr u32 RIP_OFFSET = 0x40 + 0xa0; // in the PS4's signal context, as in ps4/vm/PlatformVM.cpp
		constexpr int SIGNAL = 27, FLAGS = 0x40 | 0x02; // SIGPROF, SA_SIGINFO | SA_RESTART, as the PS4's kernel numbers them

		pthread_t s_thread; // the one that is sampled: EE, VU1 with vm-profile-vu1, or GS with vm-profile-gs-code
		bool s_vu1 = false, s_gs = false;
		pthread_t s_sampler_thread;
		std::atomic<bool> s_run{false};
		std::atomic<u32> s_count{0};

		struct Line { u64 address; u32 count; };
		struct Buffers
		{
			u64 samples[MAX_SAMPLES]; // written by the signal handler on the sampled thread
			u64 sorted[MAX_SAMPLES];
			Line lines[MAX_SAMPLES];
		};
		// Where a watched thread is during a freeze. Written by its signal handler while ready is false.
		constexpr u32 MAX_CALLERS = 24, STACK_WORDS = 1024;
		constexpr u64 TEXT_SIZE = 0x1800000; // more than the program's code
		constexpr u64 FREEZE_TICKS = 20 * 1600000; // 20 ms, time stamp counter at 1.6 GHz
		struct Place
		{
			pthread_t thread;
			std::atomic<bool> ready{false};
			u64 address, callers[MAX_CALLERS];
			u32 count;
		};
		Place s_places[WatchedCount];
		bool s_have_places = false;

		void NotePlace(Place& place, u32 index, const u8* context)
		{
			if (place.ready.load(std::memory_order_acquire))
				return;
			u64 rsp;
			std::memcpy(&place.address, context + RIP_OFFSET, sizeof(u64));
			std::memcpy(&rsp, context + RSP_OFFSET, sizeof(u64));
			const u64 text = reinterpret_cast<uptr>(__text_start), top = s_stack_top[index].load(std::memory_order_relaxed);
			place.count = 0;
			if (rsp < top && (rsp & 7) == 0)
			{
				const u64* const words = reinterpret_cast<const u64*>(rsp);
				const u64 count = std::min<u64>((top - rsp) / sizeof(u64), STACK_WORDS);
				for (u64 i = 0; i < count && place.count < MAX_CALLERS; i++)
				{
					if (words[i] - text < TEXT_SIZE)
						place.callers[place.count++] = words[i];
				}
			}
			place.ready.store(true, std::memory_order_release);
		}

		// Called about once a millisecond on the sampler's thread.
		void WatchFreeze(std::FILE*& file)
		{
			static u32 s_calls = 0;
			if (!s_have_places)
				return;
			const u64 since = PS4EEWait::s_gs_since.load(std::memory_order_relaxed), now = __builtin_ia32_rdtsc();
			const bool frozen = since != 0 && now > since && now - since > FREEZE_TICKS;
			for (u32 i = 0; i < WatchedCount; i++)
			{
				Place& place = s_places[i];
				if (!place.ready.load(std::memory_order_acquire))
					continue;
				if (!file)
					file = std::fopen("/data/PS4SX2/logs/gs-freezes.txt", "wb");
				if (file)
				{
					std::fprintf(file, "%s wait_ms=%.1f at %llx callers", i == GSThread ? "GS" : "VU1",
						since != 0 && now > since ? static_cast<double>(now - since) / 1.6e6 : 0.0, static_cast<unsigned long long>(place.address));
					for (u32 k = 0; k < place.count; k++)
						std::fprintf(file, " %llx", static_cast<unsigned long long>(place.callers[k]));
					std::fputc('\n', file);
					std::fflush(file);
				}
				place.ready.store(false, std::memory_order_release);
			}
			if (frozen && (s_calls++ & 3) == 0)
			{
				for (Place& place : s_places)
					pthread_kill(place.thread, SIGNAL);
			}
		}

		Buffers* s_memory = nullptr; // half a megabyte, only taken when the sampler is used; stays for a late signal

		void Handler(int, siginfo_t*, void* context)
		{
			if (!context)
				return;
			const pthread_t self = pthread_self();
			if (!pthread_equal(self, s_thread))
			{
				for (u32 i = 0; i < WatchedCount && s_have_places; i++)
				{
					if (pthread_equal(self, s_places[i].thread))
						NotePlace(s_places[i], i, static_cast<const u8*>(context));
				}
				return;
			}
			const u32 n = s_count.load(std::memory_order_relaxed);
			if (n >= MAX_SAMPLES)
				return;
			std::memcpy(&s_memory->samples[n], static_cast<const u8*>(context) + RIP_OFFSET, sizeof(u64));
			s_count.store(n + 1, std::memory_order_release);
		}

		// One window: "== <number> samples=<n>", then "<address> <count>", the most frequent first.
		void Report(std::FILE* file, u32 window)
		{
			u64* const sorted = s_memory->sorted;
			Line* const lines = s_memory->lines;
			const u32 n = std::min(s_count.load(std::memory_order_acquire), MAX_SAMPLES);
			std::memcpy(sorted, s_memory->samples, n * sizeof(u64));
			s_count.store(0, std::memory_order_release);
			std::sort(sorted, sorted + n);
			u32 count = 0;
			for (u32 i = 0; i < n; i++)
			{
				if (count == 0 || lines[count - 1].address != sorted[i])
					lines[count++] = {sorted[i], 0};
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
			std::FILE* freezes = nullptr;
			for (u32 window = 0; s_run.load(std::memory_order_acquire); window++)
			{
				for (u32 i = 0; i < 9000 && s_run.load(std::memory_order_acquire); i++) // 9000 sleeps take ~10 seconds
				{
					usleep(1000);
					pthread_kill(s_thread, SIGNAL);
					WatchFreeze(freezes);
				}
				usleep(2000); // the last signal has been handled by then
				Report(file, window);
			}
			std::fclose(file);
			if (freezes)
				std::fclose(freezes);
			return nullptr;
		}
	} // namespace

	void Start()
	{
		if (s_run.load(std::memory_order_acquire))
			return;
		void* const gs = MTGS::GetThreadHandle();
		void* const vu1 = vu1Thread.GetThreadHandle();
		s_vu1 = vu1 != nullptr && access("/data/PS4SX2/vm-profile-vu1", F_OK) == 0;
		s_gs = !s_vu1 && gs != nullptr && access("/data/PS4SX2/vm-profile-gs-code", F_OK) == 0;
		if (!s_vu1 && !s_gs && access("/data/PS4SX2/vm-profile-cpu", F_OK) != 0)
			return;
		if (!s_memory)
			s_memory = new (std::nothrow) Buffers;
		if (!s_memory)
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
		s_thread = s_vu1 ? reinterpret_cast<pthread_t>(vu1) : s_gs ? reinterpret_cast<pthread_t>(gs) : pthread_self();
		s_count.store(0, std::memory_order_release);
		remove("/data/PS4SX2/logs/gs-freezes.txt");
		s_have_places = gs != nullptr && vu1 != nullptr;
		s_places[GSThread].thread = reinterpret_cast<pthread_t>(gs);
		s_places[VU1Thread].thread = reinterpret_cast<pthread_t>(vu1);
		for (Place& place : s_places)
			place.ready.store(false, std::memory_order_relaxed);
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
		if (!s_run.exchange(false, std::memory_order_acq_rel))
			return;
		pthread_join(s_sampler_thread, nullptr);
		if (s_gs)
			return; // no translated code there
		if (s_vu1)
		{
			vu1Thread.WaitVU(); // nothing may be translated during the dump
			OrbisVU1Dump();
			return;
		}
		if (std::FILE* const file = std::fopen("/data/PS4SX2/logs/cpu-blocks.txt", "wb"))
		{
			PS4WriteBlockList(file);
			std::fclose(file);
		}
	}
} // namespace PS4CPUSampler
