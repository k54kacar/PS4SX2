// SPDX-License-Identifier: GPL-3.0+
// (AI-assisted) See SoundThreadPS4.h. Needs proper testing on the console.
#include "SoundThreadPS4.h"
#include "ThreadAffinityPS4.h"

#include "common/Threading.h"

#include <atomic>
#include <immintrin.h>
#include <memory>
#include <pthread.h>

extern void ProbeLog(const char* format, ...);

namespace PS4SoundThread
{
	bool enabled = true;
	bool Detail::block_out = false;
	std::uint32_t Detail::block_end = 0;

	namespace
	{
		enum State : std::uint32_t
		{
			Idle, // nothing out, or the block is finished
			Ready, // submitted, nobody works on it yet
			Mixing, // claimed by the worker or by the EE thread
		};
		struct Block
		{
			std::uint32_t count = 0;
			std::uint32_t mxcsr = 0; // the EE thread's rounding and denormal mode, for the same output to the last bit
		};
		std::atomic<std::uint32_t> s_state{Idle};
		Block s_block; // written before Ready, read after claiming
		void (*s_mix)(std::uint32_t) = nullptr;
		std::unique_ptr<Threading::KernelSemaphore> s_work;
		std::atomic<bool> s_quit{false};
		pthread_t s_thread{};
		bool s_running = false;

		// Written by the EE thread, read and compared with the previous values by the logger.
		struct Counters
		{
			std::atomic<std::uint64_t> blocks{0}, samples{0}, ee_samples{0}, taken_back{0}, waits{0}, wait_ticks{0};
		} s_counters;
		void Add(std::atomic<std::uint64_t>& counter, std::uint64_t value)
		{
			counter.store(counter.load(std::memory_order_relaxed) + value, std::memory_order_relaxed);
		}

		bool Claim()
		{
			std::uint32_t expected = Ready;
			return s_state.compare_exchange_strong(expected, Mixing, std::memory_order_acquire, std::memory_order_relaxed);
		}

		void* Entry(void*)
		{
			Threading::SetNameOfCurrentThread("PS4 SPU2 mixer");
			PS4ThreadAffinity::ConfineCurrentThreadToHelperCores("SPU2 mixer"); // it starts with the EE thread's core
			for (;;)
			{
				s_work->Wait();
				if (s_quit.load(std::memory_order_acquire))
					return nullptr;
				if (!Claim())
					continue; // the EE thread needed it earlier
				_mm_setcsr(s_block.mxcsr);
				s_mix(s_block.count);
				s_state.store(Idle, std::memory_order_release);
			}
		}
	} // namespace

	void Start(void (*mix)(std::uint32_t count))
	{
		Stop();
		if (!enabled)
			return;
		s_mix = mix;
		s_quit.store(false, std::memory_order_relaxed);
		s_state.store(Idle, std::memory_order_relaxed);
		s_work = std::make_unique<Threading::KernelSemaphore>();
		pthread_attr_t attr;
		int result = pthread_attr_init(&attr);
		if (result == 0)
		{
			pthread_attr_setstacksize(&attr, 256 * 1024);
			result = pthread_create(&s_thread, &attr, &Entry, nullptr);
			pthread_attr_destroy(&attr);
		}
		s_running = result == 0;
		ProbeLog("Sound thread: %s (%d)\n", s_running ? "started" : "failed, mixing on the EE thread", result);
	}

	void Stop()
	{
		Sync();
		if (!s_running)
			return;
		s_quit.store(true, std::memory_order_release);
		s_work->Post();
		pthread_join(s_thread, nullptr);
		s_running = false;
		s_work.reset();
	}

	bool Submit(std::uint32_t count, std::uint32_t end_position)
	{
		if (!s_running)
			return false;
		s_block = {count, _mm_getcsr()};
		Detail::block_out = true;
		Detail::block_end = end_position;
		s_state.store(Ready, std::memory_order_release);
		s_work->Post();
		Add(s_counters.blocks, 1);
		Add(s_counters.samples, count);
		return true;
	}

	void Detail::Take()
	{
		block_out = false;
		if (Claim())
		{
			s_mix(s_block.count);
			s_state.store(Idle, std::memory_order_relaxed);
			Add(s_counters.taken_back, 1);
			return;
		}
		if (s_state.load(std::memory_order_acquire) == Idle)
			return;
		const std::uint64_t start = __builtin_ia32_rdtsc();
		while (s_state.load(std::memory_order_acquire) != Idle)
			_mm_pause();
		Add(s_counters.waits, 1);
		Add(s_counters.wait_ticks, __builtin_ia32_rdtsc() - start);
	}

	void CountMixedOnEE(std::uint32_t samples) { Add(s_counters.ee_samples, samples); }

	void LogInterval(double seconds, void (*log)(const char*, ...))
	{
		static std::uint64_t previous[6];
		const std::uint64_t now[6] = {s_counters.blocks.load(std::memory_order_relaxed), s_counters.samples.load(std::memory_order_relaxed),
			s_counters.ee_samples.load(std::memory_order_relaxed), s_counters.taken_back.load(std::memory_order_relaxed),
			s_counters.waits.load(std::memory_order_relaxed), s_counters.wait_ticks.load(std::memory_order_relaxed)};
		double rate[6];
		for (unsigned i = 0; i < 6; i++)
		{
			rate[i] = seconds > 0.0 ? static_cast<double>(now[i] - previous[i]) / seconds : 0.0;
			previous[i] = now[i];
		}
		if (seconds <= 0.0 || rate[1] + rate[2] <= 0.0)
			return;
		// TSC of the base PS4: about 1.6 GHz.
		log("Sound mixing: own_core=%d blocks_per_s=%.0f samples_per_s=%.0f on_EE_samples_per_s=%.0f taken_back_per_s=%.0f waits_per_s=%.0f wait_ms_per_s=%.1f\n",
			enabled ? 1 : 0, rate[0], rate[1], rate[2], rate[3], rate[4], rate[5] / 1.6e6);
	}
} // namespace PS4SoundThread
